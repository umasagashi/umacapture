// Wiring tests for CharaDetailRecognizer: each of the three inputs its constructor subscribes to reaches the
// method it is meant to reach, and answers on the output it is meant to answer on -- and a new record reaches the
// store's active root only whole, by one move, before it is announced.
//
// The recognizer here is the production one, built by its production constructor, so the subscriptions under test
// are the ones the app runs. Its predictors come from the test target's makePredictor
// (fake_predictor_factory.cpp), which loads no model: nothing below depends on what a prediction says, only on
// which channel answers, how often, and with which of the forwarded values. The config is the shipped
// recognizer.json. All connections are direct, so every send() delivers synchronously and no case waits.
//
// What these cases cannot see: which roots startPipeline hands the recognizer. The pipeline wiring tests
// (core/test_native_api_pipeline_wiring.cpp) read that off a running pipeline, and the golden suite, whose every
// case reads its records out of the active root, fails if a recognized record never arrives there.

#include <doctest/doctest.h>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <vector>

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#include <opencv2/opencv.hpp>
#pragma clang diagnostic pop

#include "chara_detail/chara_detail_recognizer.h"
#include "cv/frame.h"
#include "util/event_util.h"
#include "util/json_util.h"

namespace uma::chara_detail {
namespace {

// A listener that counts how many methods were registered on it, and forwards each registration to a real
// connection so that sending on that connection still reaches the recognizer.
template<typename... Args>
class CountingListener : public event_util::event_util_impl::ListenerInterface<Args...> {
public:
    explicit CountingListener(event_util::Connection<Args...> target)
        : target(std::move(target)) {}

    void listen(const std::function<void(Args...)> &method) override {
        ++registrations;
        target->listen(method);
    }

    int registrations = 0;

private:
    event_util::Connection<Args...> target;
};

// A root no case creates: every record under it is missing, so recognize() fails at its first read.
std::filesystem::path missingRecordRoot() {
    static const auto root = std::filesystem::temp_directory_path()
                             / ("uma_recognizer_wiring_no_records_" + std::to_string(std::random_device{}()));
    return root;
}

recognizer_config::CharaDetailRecognizerConfig shippedRecognizerConfig() {
    const auto path = std::filesystem::path(TEST_ASSET_CONFIG_DIR) / "chara_detail" / "recognizer.json";
    return json_util::read(path).get<recognizer_config::CharaDetailRecognizerConfig>();
}

// Everything a case sends on and reads from, around one production recognizer.
struct Wiring {
    event_util::Connection<RecordInfo> recognize_ready = event_util::makeDirectConnection<RecordInfo>();
    event_util::Connection<RecordInfo> recognize_completed = event_util::makeDirectConnection<RecordInfo>();
    event_util::Connection<RecordInfo> recognize_failed = event_util::makeDirectConnection<RecordInfo>();
    event_util::Connection<RecordInfo> update_ready = event_util::makeDirectConnection<RecordInfo>();
    event_util::Connection<RecordInfo> update_completed = event_util::makeDirectConnection<RecordInfo>();
    event_util::Connection<Frame, RecordInfo, recognizer_impl::SelfFactorWindow, bool> factor_probe_ready =
        event_util::makeDirectConnection<Frame, RecordInfo, recognizer_impl::SelfFactorWindow, bool>();
    event_util::Connection<std::vector<record::Factor>, std::size_t, bool, RecordInfo> factor_probe_completed =
        event_util::makeDirectConnection<std::vector<record::Factor>, std::size_t, bool, RecordInfo>();
    event_util::Connection<std::string> error = event_util::makeDirectConnection<std::string>();

    std::shared_ptr<CountingListener<RecordInfo>> recognize_ready_spy =
        std::make_shared<CountingListener<RecordInfo>>(recognize_ready);

    std::vector<RecordInfo> recognized;
    std::vector<RecordInfo> failed;
    std::vector<RecordInfo> updated;
    struct Probe {
        std::size_t factor_limit;
        bool cue_owed;
        std::string record_id;
    };
    std::vector<Probe> probes;
    std::vector<std::string> errors;

    // Called on the completion channel, before the case's own record of it, while the recognizer is still inside
    // the send. A case that sets it observes the disk at the moment the record is announced.
    std::function<void(const RecordInfo &)> on_completed;

    std::unique_ptr<CharaDetailRecognizer> recognizer;

    // Under `root`: `assembly` (where new records are assembled), `active` (the store's active root) and `modules`.
    explicit Wiring(const std::filesystem::path &root = missingRecordRoot()) {
        recognize_completed->listen([this](const RecordInfo &info) {
            if (on_completed) {
                on_completed(info);
            }
            recognized.push_back(info);
        });
        recognize_failed->listen([this](const RecordInfo &info) { failed.push_back(info); });
        update_completed->listen([this](const RecordInfo &info) { updated.push_back(info); });
        factor_probe_completed->listen(
            [this](const std::vector<record::Factor> &, std::size_t limit, bool cue, const RecordInfo &info) {
                probes.push_back({limit, cue, info.record_id});
            });
        error->listen([this](const std::string &message) { errors.push_back(message); });

        const auto config = shippedRecognizerConfig();
        const auto module_root = root / "modules";
        const auto factor_rows =
            std::make_shared<const recognizer_impl::FactorRowReader>(module_root, config.factor_tab);
        recognizer = std::make_unique<CharaDetailRecognizer>(
            "wiring_test_trainer",
            root / "assembly",
            root / "active",
            module_root,
            factor_rows,
            recognize_ready_spy,
            recognize_completed,
            recognize_failed,
            update_ready,
            update_completed,
            factor_probe_ready,
            factor_probe_completed,
            error,
            config);
    }
};

// A factor-tab frame at the shipped geometry: the page background, the green header at the top of the scroll
// area, and two factor rows under it. Only its shape matters; what the fake predictors read from it does not.
constexpr int kFrameWidth = 736;
constexpr int kFrameHeight = 1308;
constexpr int kContentTop = 596;  // 0.8093 (the shipped scroll area's top) of the frame width

cv::Mat factorTabFrame() {
    cv::Mat mat(kFrameHeight, kFrameWidth, CV_8UC3, cv::Scalar(240, 240, 240));
    const auto band = [&mat](int x0, int x1, int y0, int y1, const cv::Scalar &bgr) {
        mat(cv::Rect(x0, y0, x1 - x0, y1 - y0)).setTo(bgr);
    };
    const int left_x0 = 175, left_x1 = 410, right_x0 = 455, right_x1 = 695;
    band(left_x0, right_x1, kContentTop + 15, kContentTop + 43, cv::Scalar(70, 200, 90));
    band(left_x0, left_x1, kContentTop + 61, kContentTop + 109, cv::Scalar(180, 180, 180));
    band(right_x0, right_x1, kContentTop + 61, kContentTop + 109, cv::Scalar(180, 180, 180));
    return mat;
}

recognizer_impl::SelfFactorWindow probeWindow(const Frame &frame, std::size_t factor_limit) {
    const auto anchor = frame.anchor();
    const Rect<double> scroll_area{
        Point<double>{0.0, anchor.mapFromFrame(Point<int>{0, kContentTop}).y()},
        Point<double>{1.0, anchor.mapFromFrame(Point<int>{0, kFrameHeight}).y() - 0.2426},
    };
    return {scroll_area, factor_limit};
}

std::filesystem::path freshRoot(const std::string &name) {
    return std::filesystem::temp_directory_path()
           / ("uma_recognizer_wiring_" + name + "_" + std::to_string(std::random_device{}()));
}

void writeModules(const std::filesystem::path &root) {
    std::filesystem::create_directories(root / "modules");
    json_util::write(root / "modules" / "version_info.json", {{"region", "jp"}, {"recognizer_version", "test"}});
}

// A record directory as the stitcher leaves it: each tab image with the sidecar Frame::open reads its
// intersection from (the whole image).
void writeStitchedTabs(const std::filesystem::path &record_dir) {
    std::filesystem::create_directories(record_dir);
    for (const auto *tab : {"skill", "factor", "campaign"}) {
        Frame::fixed(factorTabFrame()).save(record_dir / (std::string(tab) + ".png"));
        json_util::write(
            record_dir / (std::string(tab) + ".json"),
            {{"intersection", Rect<int>{Point<int>{0, 0}, Point<int>{kFrameWidth, kFrameHeight}}}});
    }
}

std::string readBytes(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

TEST_CASE("a factor probe sent to the recognizer comes back on the completion channel with the limit and cue it was sent") {
    REQUIRE_FALSE(std::filesystem::exists(missingRecordRoot()));
    Wiring wiring;
    const Frame frame = Frame::fixed(factorTabFrame());

    // Neither value is one the recognizer could produce by itself: the limit is none of the shipped layouts'
    // prefix lengths, and the cue is the non-default one.
    wiring.factor_probe_ready->send(frame, RecordInfo{"probe_record", record::RecordType::Standard},
                                    probeWindow(frame, 3), true);

    REQUIRE(wiring.probes.size() == 1);
    CHECK(wiring.probes[0].factor_limit == 3);
    CHECK(wiring.probes[0].cue_owed == true);
    // The session the frame was latched in comes back with the result, so the front end can tell a late result of
    // a discarded session from the current one's.
    CHECK(wiring.probes[0].record_id == "probe_record");
    CHECK(wiring.errors.empty());
    CHECK(wiring.recognized.empty());
    CHECK(wiring.failed.empty());
    CHECK(wiring.updated.empty());
}

TEST_CASE("an update request for a record that cannot be read is reported on the error channel") {
    REQUIRE_FALSE(std::filesystem::exists(missingRecordRoot()));
    Wiring wiring;

    // No record_type, as the Windows regeneration and wasm updateRecord send it: the recognizer has to recover the
    // type from the record's own record.json, and that is the first thing a missing record fails on.
    wiring.update_ready->send(RecordInfo{"missing"});

    // The update path is the only one that reports a failure on this channel, so the message also proves the
    // request was routed to update mode.
    REQUIRE(wiring.errors.size() == 1);
    CHECK(wiring.errors[0]
          == "updateRecord failed for record_id=missing: record.json not found, cannot resolve record_type");
    CHECK(wiring.updated.empty());
    CHECK(wiring.recognized.empty());
    CHECK(wiring.failed.empty());
    CHECK(wiring.probes.empty());
    CHECK_FALSE(std::filesystem::exists(missingRecordRoot()));
}

TEST_CASE("a re-recognized record is saved to recognized.json with the app's record format, leaving record.json") {
    // A record written before the format change carries 1.0.0, and the loader corrects every record below 2.0.0
    // once more; a re-recognition that kept the old value would have its fresh reading corrected a second time.
    const auto root = freshRoot("update");
    const auto record_dir = root / "active" / "old_record";
    writeModules(root);
    writeStitchedTabs(record_dir);
    record::CharaDetailRecord old_record{};
    old_record.metadata.format_version = "1.0.0";
    old_record.metadata.record_id.self = "old_record";
    old_record.metadata.record_type = record::RecordType::Standard;
    json_util::write(record_dir / "record.json", old_record, 4);
    const auto old_bytes = readBytes(record_dir / "record.json");

    {
        Wiring wiring(root);
        wiring.update_ready->send(RecordInfo{"old_record"});
        CHECK(wiring.errors.empty());
        CHECK(wiring.failed.empty());
        REQUIRE(wiring.updated.size() == 1);
    }
    // Worked on in place: a re-recognition neither assembles nor moves anything.
    CHECK_FALSE(std::filesystem::exists(root / "assembly"));
    // The result goes to recognized.json; record.json is the app's and is only read here.
    const auto saved = json_util::read(record_dir / "recognized.json").get<record::CharaDetailRecord>();
    CHECK(saved.metadata.format_version == "2.0.0");
    CHECK(readBytes(record_dir / "record.json") == old_bytes);
    // The record_<ts>.json backup is still a copy of the record.json that was re-recognized.
    std::vector<std::filesystem::path> backups;
    for (const auto &entry : std::filesystem::directory_iterator(record_dir)) {
        const auto name = entry.path().filename().string();
        if (name.rfind("record_", 0) == 0 && entry.path().extension() == ".json") {
            backups.push_back(entry.path());
        }
    }
    REQUIRE(backups.size() == 1);
    CHECK(readBytes(backups.front()) == old_bytes);

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

TEST_CASE("a new record with a factor card left below its last list fails instead of entering the store") {
    // The reading ended before the card, so its lists are short. Without the card the same tabs are recognized and
    // stored (the resize case below).
    const auto root = freshRoot("leftover_card");
    const auto assembly_dir = root / "assembly" / "short_record";
    writeModules(root);
    writeStitchedTabs(assembly_dir);
    // The three searches after the only row end within 160 px of its top; this card starts 200 px below it.
    auto mat = factorTabFrame();
    mat(cv::Rect(175, kContentTop + 261, 235, 48)).setTo(cv::Scalar(180, 180, 180));
    Frame::fixed(mat).save(assembly_dir / "factor.png");

    {
        Wiring wiring(root);
        wiring.recognize_ready->send(RecordInfo{"short_record", record::RecordType::Standard});
        REQUIRE(wiring.failed.size() == 1);
        CHECK(wiring.failed[0].record_id == "short_record");
        CHECK(wiring.recognized.empty());
    }
    CHECK_FALSE(std::filesystem::exists(root / "active" / "short_record"));
    CHECK_FALSE(std::filesystem::exists(assembly_dir / "recognized.json"));

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

TEST_CASE("prediction.json copies the side JSONs' resize facts, on capture and again on re-recognition") {
    const auto root = std::filesystem::temp_directory_path()
                      / ("uma_recognizer_wiring_frame_resize_" + std::to_string(std::random_device{}()));
    // A new record is assembled under `assembly` and moved into the store's `active` root once recognized.
    const auto assembly_dir = root / "assembly" / "resized_record";
    const auto record_dir = root / "active" / "resized_record";
    std::filesystem::create_directories(assembly_dir);
    std::filesystem::create_directories(root / "modules");
    json_util::write(root / "modules" / "version_info.json", {{"region", "jp"}, {"recognizer_version", "test"}});
    const json_util::Json facts = TabFrameResize{
        ForwardedFrameResize{Range<int>{540, 720}, Size<int>{404, 718}, 404, 540},
        {{ForwardedFrameResize{Range<int>{540, 720}, Size<int>{404, 718}, 404, 540}, 7}},
    };
    // skill and factor carry the facts; campaign's side JSON is one written without them.
    for (const auto *tab : {"skill", "factor", "campaign"}) {
        Frame::fixed(factorTabFrame()).save(assembly_dir / (std::string(tab) + ".png"));
        json_util::Json side{{"intersection", Rect<int>{Point<int>{0, 0}, Point<int>{kFrameWidth, kFrameHeight}}}};
        if (std::string(tab) != "campaign") {
            side["frame_resize"] = facts;
        }
        json_util::write(assembly_dir / (std::string(tab) + ".json"), side);
    }

    const auto copied = [&] { return json_util::read(record_dir / "prediction.json")["frame_resize"]; };
    {
        Wiring wiring(root);
        wiring.recognize_ready->send(RecordInfo{"resized_record", record::RecordType::Standard});
        REQUIRE(wiring.recognized.size() == 1);
    }
    const auto on_capture = copied();
    // The factor list's alignment is written beside them. The fixture's factor tab has no banner to measure, so
    // the alignment states the nominal left edge with no shift.
    const auto prediction = json_util::read(record_dir / "prediction.json");
    REQUIRE(prediction.contains("factor_tab_alignment"));
    const auto alignment = prediction["factor_tab_alignment"];
    CAPTURE(alignment.dump());
    const json_util::Json unmeasured{
        {"measured", false}, {"banner_left_edge", nullptr}, {"nominal_left", 31}, {"shift", 0}};
    CHECK(alignment == unmeasured);
    // Checked as an object first, so a null copy fails as a wrong value instead of throwing on the subscript.
    CAPTURE(on_capture.dump());
    REQUIRE(on_capture.is_object());
    CHECK(on_capture["skill"] == facts);
    CHECK(on_capture["factor"] == facts);
    CHECK(on_capture["campaign"].is_null());

    std::filesystem::remove(record_dir / "prediction.json");
    // A re-recognition resolves the record type from record.json, which only the app writes; the recognized result
    // stands in for it, as the app composes record.json from it.
    std::filesystem::copy_file(record_dir / "recognized.json", record_dir / "record.json");
    {
        Wiring wiring(root);
        wiring.update_ready->send(RecordInfo{"resized_record"});
        CHECK(wiring.errors.empty());
        REQUIRE(wiring.updated.size() == 1);
    }
    CHECK(copied() == on_capture);

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

TEST_CASE("the capture input is subscribed once and a failed capture is reported as that record's failure") {
    REQUIRE_FALSE(std::filesystem::exists(missingRecordRoot()));
    Wiring wiring;

    CHECK(wiring.recognize_ready_spy->registrations == 1);

    // A new record that cannot be read fails on the capture's own channel, with its id. An error on the update
    // channel would mean this input reached update mode.
    wiring.recognize_ready->send(RecordInfo{"missing", record::RecordType::Standard});
    // Without a record_type too, as the CLI's `recognize --id` sends it.
    wiring.recognize_ready->send(RecordInfo{"missing"});

    REQUIRE(wiring.failed.size() == 2);
    CHECK(wiring.failed[0].record_id == "missing");
    CHECK(wiring.failed[1].record_id == "missing");
    CHECK(wiring.errors.empty());
    CHECK(wiring.recognized.empty());
    CHECK(wiring.updated.empty());
    CHECK(wiring.probes.empty());
    // Nothing reached the store, not even its root.
    CHECK_FALSE(std::filesystem::exists(missingRecordRoot()));
}

TEST_CASE("a new record is in the store with its result when it is announced and not there before") {
    const auto root = freshRoot("capture");
    writeModules(root);
    writeStitchedTabs(root / "assembly" / "new_record");

    bool active_had_result = false;
    bool active_had_prediction = false;
    bool assembly_still_there = true;
    Wiring wiring(root);
    wiring.on_completed = [&](const RecordInfo &info) {
        const auto active = root / "active" / info.record_id;
        active_had_result = std::filesystem::exists(active / "recognized.json");
        active_had_prediction = std::filesystem::exists(active / "prediction.json");
        assembly_still_there = std::filesystem::exists(root / "assembly" / info.record_id);
    };

    // The whole recognition, up to the result, runs before anything is under the store's root.
    REQUIRE_FALSE(std::filesystem::exists(root / "active"));
    wiring.recognize_ready->send(RecordInfo{"new_record", record::RecordType::Standard});

    CHECK(wiring.failed.empty());
    CHECK(wiring.errors.empty());
    REQUIRE(wiring.recognized.size() == 1);
    CHECK(wiring.recognized[0].record_id == "new_record");
    // At the moment of the announcement the record is in the store whole, and it was moved, not copied.
    CHECK(active_had_result);
    CHECK(active_had_prediction);
    CHECK_FALSE(assembly_still_there);
    const auto saved =
        json_util::read(root / "active" / "new_record" / "recognized.json").get<record::CharaDetailRecord>();
    CHECK(saved.metadata.record_id.self == "new_record");
    CHECK(std::filesystem::exists(root / "active" / "new_record" / "skill.png"));

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

TEST_CASE("a new record whose move into the store fails is reported as failed and never announced") {
    const auto root = freshRoot("collision");
    writeModules(root);
    writeStitchedTabs(root / "assembly" / "taken");
    // A directory of the same id is already in the store. The move must not merge into it or replace it.
    std::filesystem::create_directories(root / "active" / "taken");
    json_util::write(root / "active" / "taken" / "record.json", {{"already", "here"}});
    const auto existing_bytes = readBytes(root / "active" / "taken" / "record.json");

    Wiring wiring(root);
    wiring.recognize_ready->send(RecordInfo{"taken", record::RecordType::Standard});

    REQUIRE(wiring.failed.size() == 1);
    CHECK(wiring.failed[0].record_id == "taken");
    CHECK(wiring.recognized.empty());
    CHECK(wiring.errors.empty());
    // The store's directory is as it was; the assembled one stays out of the store.
    CHECK_FALSE(std::filesystem::exists(root / "active" / "taken" / "recognized.json"));
    CHECK(readBytes(root / "active" / "taken" / "record.json") == existing_bytes);
    CHECK(std::filesystem::exists(root / "assembly" / "taken" / "recognized.json"));

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

}  // namespace
}  // namespace uma::chara_detail
