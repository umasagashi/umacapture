#include "chara_detail/chara_detail_recognizer.h"

// Every constructor of the recognizers and the decoders that read a prediction's outputs live here, once for
// every platform. A production constructor obtains its predictors from makePredictor
// (chara_detail/recognizer_prediction.h), the one piece each build defines for itself; an injection constructor
// takes pre-built predictors, so the scan logic can be tested against fakes.
//
// INVARIANT: this translation unit must stay ONNX-free. It is compiled into the desktop app, the Wasm module
// (which links no onnxruntime) and the onnxruntime-less umacapture_tests target, so it must NEVER name
// recognizer::Model or include cv/model.h. The tripwire below fails the build loudly if the onnxruntime header
// leaks in transitively.
#ifdef ORT_API_VERSION
#error "chara_detail_recognizer.cpp must stay ONNX-free; the onnxruntime header leaked in (see the note above)."
#endif

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <map>
#include <stdexcept>
#include <utility>

#include "chara_detail/chara_detail_search_helpers.h"
#include "chara_detail/recognizer_prediction.h"
#include "util/error_util.h"
#include "util/logger_util.h"

namespace uma::chara_detail {

namespace recognizer_impl {

// Decoders (chara_detail/recognizer_prediction.h). Each platform's predictor hands its outputs to these.

namespace {

template<typename Result>
recognizer::Predicted<Result> predicted(Result result, float confidence) {
    json_util::Json json = {{"confidence", confidence}, {"label", result}};
    return {std::move(result), confidence, std::move(json)};
}

}  // namespace

recognizer::Predicted<int> IndexDecoder::decode(const recognizer::PredictionOutputs &out) {
    const auto result = static_cast<int>(out.int64At(0));
    return predicted(result, out.floatAt(1));
}

recognizer::Predicted<Chara> CharaDecoder::decode(const recognizer::PredictionOutputs &out) {
    Chara result{
        static_cast<int>(out.int64At(0)),  // icon
        static_cast<int>(out.int64At(2)),  // chara
        static_cast<int>(out.int64At(4)),  // card
        static_cast<bool>(out.int64At(6)),  // rental
        // record_type_index (output 8), not rental_index (output 6): the model has a dedicated record-type head
        // with values 0-3 (see record::RecordType). Read it as int, not bool, so a FriendStandard/
        // FriendInheritance value (>= 2) is not truncated to 1.
        static_cast<int>(out.int64At(8)),
    };
    const auto confidence =
        std::min({out.floatAt(1), out.floatAt(3), out.floatAt(5), out.floatAt(7), out.floatAt(9)});
    return predicted(std::move(result), confidence);
}

recognizer::Predicted<RacePlace> RacePlaceDecoder::decode(const recognizer::PredictionOutputs &out) {
    RacePlace result{
        static_cast<int>(out.int64At(0)),  // place
        static_cast<int>(out.int64At(2)),  // ground
        static_cast<int>(out.int64At(4)),  // distance
        static_cast<int>(out.int64At(6)),  // variation
    };
    const auto confidence = std::min({out.floatAt(1), out.floatAt(3), out.floatAt(5), out.floatAt(7)});
    return predicted(std::move(result), confidence);
}

recognizer::Predicted<std::string> DateTimeDecoder::decode(const recognizer::PredictionOutputs &out) {
    auto result = formatTrainedDate(out.int64At(0));
    return predicted(std::move(result), out.floatAt(1));
}

json_util::Json PredictionHistory::toJson() const {
    vlog_debug(records.size());
    return records;
}

StatusHeaderRecognizer::StatusHeaderRecognizer(
    const std::filesystem::path &module_root_dir, const recognizer_config::StatusHeaderConfig &config)
    : config(config)
    , evaluation_value_model(
          makePredictor<IndexDecoder>(module_root_dir, config.evaluation.module_path, "evaluation_value"))
    , status_value_model(makePredictor<IndexDecoder>(module_root_dir, config.status.module_path, "status_value"))
    , aptitude_model(makePredictor<IndexDecoder>(module_root_dir, config.aptitude.module_path, "aptitude")) {
}

StatusHeaderRecognizer::StatusHeaderRecognizer(
    const recognizer_config::StatusHeaderConfig &config,
    std::unique_ptr<const recognizer::Predictor<int>> evaluation_value_model,
    std::unique_ptr<const recognizer::Predictor<int>> status_value_model,
    std::unique_ptr<const recognizer::Predictor<int>> aptitude_model)
    : config(config)
    , evaluation_value_model(std::move(evaluation_value_model))
    , status_value_model(std::move(status_value_model))
    , aptitude_model(std::move(aptitude_model)) {
}

void StatusHeaderRecognizer::recognize(
    const Frame &frame,
    const RecordInfo &record_info,
    record::CharaDetailRecord &record,
    PredictionHistory &history) const {
    if (!record::isInheritanceOnly(record_info.record_type.value())) {
        record.evaluation_value = predict(*evaluation_value_model, frame, config.evaluation.rect, history);
        record.status = predict(*status_value_model, frame, config.status.rects, history);
    }
    record.aptitudes = predict(*aptitude_model, frame, config.aptitude.rects, history);
}

SkillTabRecognizer::SkillTabRecognizer(
    const std::filesystem::path &module_root_dir, const recognizer_config::SkillTabConfig &config)
    : config(config)
    , skill_model(makePredictor<IndexDecoder>(module_root_dir, config.module_path, "skill"))
    , skill_level_model(makePredictor<IndexDecoder>(module_root_dir, config.skill_level.module_path, "skill_level")) {
}

SkillTabRecognizer::SkillTabRecognizer(
    const recognizer_config::SkillTabConfig &config,
    std::unique_ptr<const recognizer::Predictor<int>> skill_model,
    std::unique_ptr<const recognizer::Predictor<int>> skill_level_model)
    : config(config)
    , skill_model(std::move(skill_model))
    , skill_level_model(std::move(skill_level_model)) {
}

void SkillTabRecognizer::recognize(
    const Frame &frame,
    const RecordInfo &record_info,
    record::CharaDetailRecord &record,
    PredictionHistory &history) const {
    if (record::isInheritanceOnly(record_info.record_type.value())) {
        record.skills = {};
        return;
    }
    const auto anchor = frame.anchor();
    const auto left_rect = anchor.absolute(config.left_rect);
    const auto right_rect = anchor.absolute(config.right_rect);

    double current_y = anchor.absolute(config.area).top() + config.vertical_margin;
    std::vector<record::Skill> skills;
    for (;;) {
        // Find next row of LEFT column.
        const auto left_column_y = findNext(frame, left_rect.topLeft().withY(current_y));
        if (!left_column_y) {
            break;
        }
        {
            const Point<double> current_column_offset = {0.0, left_column_y.value()};
            const int skill_id = predict(*skill_model, frame, left_rect + current_column_offset, history);
            // Only the very first entry (the top-left skill, recognized before any other) carries a level:
            // on this screen a skill level is displayed for the trainee's own headline skill alone, so the
            // skill-level model is run only for it. Every later skill (left or right column) is stored
            // without a level. The `skills.empty()` gate expresses "this is that first entry".
            if (!skills.empty()) {
                skills.push_back({skill_id});
            } else {
                const int skill_level = predict(
                    *skill_level_model,
                    frame,
                    anchor.absolute(config.skill_level.rect) + current_column_offset,
                    history);
                skills.push_back({skill_id, skill_level});  // The model outputs the level shown on screen.
            }
        }

        // Find next row of RIGHT column.
        const auto right_column_y = findNext(frame, right_rect.topLeft().withY(current_y));
        if (!right_column_y) {
            break;
        }
        {
            const Point<double> current_column_offset = {0.0, right_column_y.value()};
            const int skill_id = predict(*skill_model, frame, right_rect + current_column_offset, history);
            skills.push_back({skill_id});
        }

        current_y = left_column_y.value() + config.vertical_delta;
    }
    record.skills = skills;
}

std::optional<double> SkillTabRecognizer::findNext(const Frame &frame, const Point<double> &scan_top_left) const {
    return searchVertical(frame, config.bg_color, scan_top_left, config.vertical_gap);
}

FactorRowReader::FactorRowReader(
    const std::filesystem::path &module_root_dir, const recognizer_config::FactorTabConfig &config)
    : FactorRowReader(
          config,
          makePredictor<IndexDecoder>(module_root_dir, config.module_path, "factor"),
          makePredictor<IndexDecoder>(module_root_dir, config.factor_rank.module_path, "factor_rank")) {
}

FactorRowReader::FactorRowReader(
    const recognizer_config::FactorTabConfig &config,
    std::unique_ptr<const recognizer::Predictor<int>> factor_model,
    std::unique_ptr<const recognizer::Predictor<int>> factor_rank_model)
    : config(config)
    , factor_model(std::move(factor_model))
    , factor_rank_model(std::move(factor_rank_model)) {
}

FactorTabRecognizer::FactorTabRecognizer(
    const std::filesystem::path &module_root_dir,
    const recognizer_config::FactorTabConfig &config,
    std::shared_ptr<const FactorRowReader> rows)
    : config(config)
    , rows(requireFactorRows(std::move(rows)))
    , character_model(makePredictor<CharaDecoder>(module_root_dir, config.trainee_icon.icon.module_path, "character"))
    , character_rank_model(
          makePredictor<IndexDecoder>(module_root_dir, config.trainee_icon.rank.module_path, "character_rank")) {
}

FactorTabRecognizer::FactorTabRecognizer(
    const recognizer_config::FactorTabConfig &config,
    std::shared_ptr<const FactorRowReader> rows,
    std::unique_ptr<const recognizer::Predictor<Chara>> character_model,
    std::unique_ptr<const recognizer::Predictor<int>> character_rank_model)
    : config(config)
    , rows(requireFactorRows(std::move(rows)))
    , character_model(std::move(character_model))
    , character_rank_model(std::move(character_rank_model)) {
}

void FactorTabRecognizer::recognize(
    const Frame &frame,
    const RecordInfo &record_info,
    record::CharaDetailRecord &record,
    CropInfo &crop_info,
    PredictionHistory &history) const {
    // Find the green banner at the top of the Factors tab to calibrate the initial Y position. The search is the
    // shared reader's (findBanner), so this read and the single-frame read find the banner by one rule.
    // The stitched image's scroll area is config.area. The alignment finds the banner from it and returns the
    // list frame every cell of the list is read through, the trainee's included.
    const auto list = rows->alignToList(frame, config.area);
    if (!list) {
        log_warning("Failed to find top banner of factor tab.");
        return;
    }
    crop_info.factor_list_alignment = list->alignment;

    // Move to the space between the banner and the first factor.
    const double scan_top = list->banner.top + config.vertical_banner_bottom_delta;

    double current_y = scan_top;
    // Every list is read in full: the limit belongs to the single-frame read only (SelfFactorWindow), and each
    // list here starts where the one before it ended, which a limited read would not reach.
    const auto self = rows->recognizeOne(list->frame, list->viewport, current_y, history, std::nullopt);
    current_y += config.vertical_chara_gap;
    const auto parent1 = rows->recognizeOne(list->frame, list->viewport, current_y, history, std::nullopt);
    current_y += config.vertical_chara_gap;
    const auto parent2 = rows->recognizeOne(list->frame, list->viewport, current_y, history, std::nullopt);

    if (const auto card_y = rows->findCardBelow(list->frame, list->viewport, current_y)) {
        throw std::runtime_error(
            "a factor card at y=" + std::to_string(card_y.value()) + " is left below the last list (read "
            + std::to_string(self.size()) + "/" + std::to_string(parent1.size()) + "/" + std::to_string(parent2.size())
            + " factors)");
    }

    record.factors = {self, parent1, parent2};

    record.trainee = recognizeTrainee(list->frame, list->viewport, record_info, scan_top, crop_info, history);
}

std::vector<record::Factor>
FactorRowReader::visibleSelfPrefix(const Frame &frame, const SelfFactorWindow &window) const {
    // Scan from the caller's scroll area, NOT from config.area: this frame is a live one, whose scroll
    // area moves with the record layout (see the header for the full reason).
    const auto list = alignToList(frame, window.scroll_area);
    if (!list) {
        log_warning("Failed to find top banner of factor tab.");
        return {};
    }

    double scan_top = list->banner.top + config.vertical_banner_bottom_delta;
    PredictionHistory history;
    return recognizeOne(list->frame, list->viewport, scan_top, history, window.factor_limit);
}

std::optional<ListFrame> FactorRowReader::alignToList(const Frame &frame, const Rect<double> &scroll_area) const {
    const auto banner = findBanner(frame, scroll_area);
    if (!banner) {
        return std::nullopt;
    }
    const auto anchor = frame.anchor();
    const auto area = anchor.mapToFrame(scroll_area);
    const Rect<int> viewport{
        {std::max(area.left(), 0), std::max(area.top(), 0)},
        Point<int>{std::min(area.right(), frame.width()), std::min(area.bottom(), frame.height())},
    };

    const int nominal = anchor.mapToFrame(Point<double>{config.banner_edge.nominal_left, 0.0, IntersectStart}).x();
    std::optional<int> edge;
    int shift = 0;
    if (banner->left_edge.has_value()) {
        edge = area.left() + banner->left_edge.value();
        const double deadband = config.banner_edge.deadband * anchor.intersection().width();
        shift = std::abs(edge.value() - nominal) <= deadband ? 0 : edge.value() - nominal;
        log_debug(
            "Factor list alignment: banner left edge {} px, nominal {} px, shift {} px.", edge.value(), nominal, shift);
    } else {
        log_warning("Factor banner's left edge could not be measured; reading the list at its nominal place.");
    }
    return ListFrame{
        banner.value(), frame.shiftedHorizontally(shift), viewport, FactorListAlignment{edge, nominal, shift}};
}

std::optional<BannerHit> FactorRowReader::findBanner(const Frame &frame, const Rect<double> &scroll_area) const {
    const auto anchor = frame.anchor();
    const auto scan = scanVertical(
        frame,
        config.bg_color,
        {
            anchor.absolute(config.left_rect).left(),
            anchor.absolute(scroll_area).top(),
        },
        config.vertical_banner_upper_gap);
    if (!scan || !scan->hit_y) {
        return std::nullopt;
    }
    const int hit_y = scan->hit_y.value();
    const auto area = anchor.mapToFrame(scroll_area);
    const int run_end_y = backgroundResumesAt(frame, config.bg_color, scan->x, hit_y, area.bottom());
    const auto left_edge = measureBannerLeftEdge(frame, hit_y, run_end_y);
    return BannerHit{
        anchor.mapFromFrame(Point<int>{scan->x, hit_y}).y(),
        scan->x - area.left(),
        hit_y - scan->start_y,
        scan->length,
        run_end_y - scan->start_y,
        left_edge.has_value() ? std::optional<int>{left_edge.value() - area.left()} : std::nullopt,
    };
}

std::optional<int> FactorRowReader::measureBannerLeftEdge(const Frame &frame, int first_row, int end_row) const {
    const auto anchor = frame.anchor();
    const auto &edge = config.banner_edge;
    const int from = anchor.mapToFrame(Point<double>{edge.search_from, 0.0, IntersectStart}).x();
    const int to = anchor.mapToFrame(Point<double>{edge.search_to, 0.0, IntersectStart}).x();
    const int rows = end_row - first_row;
    if (rows <= 0 || from < 0 || to >= frame.width() || to <= from) {
        return std::nullopt;
    }
    const auto background = [&](int x, int y) {
        return frame.isIn(config.bg_color, anchor.mapFromFrame(Point<int>{x, y}));
    };

    std::vector<int> values;
    for (int y = first_row; y < end_row; y++) {
        if (!background(from, y)) {
            continue;
        }
        for (int x = from + 1; x <= to; x++) {
            if (!background(x, y)) {
                values.push_back(x);
                break;
            }
        }
    }

    const auto majority = static_cast<std::size_t>((rows + 1) / 2);
    if (values.size() < majority) {
        return std::nullopt;
    }
    const auto median = values.begin() + static_cast<std::ptrdiff_t>((values.size() - 1) / 2);
    std::nth_element(values.begin(), median, values.end());
    const int edge_x = *median;
    const auto close_to_edge =
        std::count_if(values.begin(), values.end(), [&](int v) { return std::abs(v - edge_x) <= 1; });
    if (static_cast<std::size_t>(close_to_edge) < majority) {
        return std::nullopt;
    }
    return edge_x;
}

record::Character FactorTabRecognizer::recognizeTrainee(
    const Frame &frame,
    const Rect<int> &viewport,
    const RecordInfo &record_info,
    const double scan_top,
    CropInfo &crop_info,
    PredictionHistory &history) const {
    const auto &anchor = frame.anchor();
    const auto reference_top = rows->findRow(frame, viewport, anchor.absolute(config.left_rect), scan_top);
    if (!reference_top.has_value()) {
        log_warning("Failed to find reference point for trainee icon.");
        return {};
    }
    const auto reference_offset = Point<double>{0, reference_top.value()};
    const auto chara_rect = anchor.absolute(config.trainee_icon.icon.rect) + reference_offset;
    const auto rank_rect = anchor.absolute(config.trainee_icon.rank.rect) + reference_offset;
    const auto icon = predict(*character_model, frame, chara_rect, history);

    const auto rank = !record::isInheritanceOnly(record_info.record_type.value())
                        ? predict(*character_rank_model, frame, rank_rect, history)
                        : 0;

    crop_info.trainee_icon = chara_rect;

    record::Character character{};
    character.icon = icon.icon;
    character.character = icon.chara;
    character.card = icon.card;
    character.rank = rank;
    // Deliberately leave character.record_type unset. The trainee's authoritative record type is the
    // scene-context-derived value stored in metadata.record_type (resolved by branch name, see
    // CharaDetailSceneContext), which is more reliable than the per-icon model head (Chara::record_type,
    // model output 8). Family members have no scene context, so FamilyTreeRecognizer::makeCharacter uses
    // that per-icon head instead.
    return character;
}

std::vector<record::Factor> FactorRowReader::recognizeOne(
    const Frame &list_frame,
    const Rect<int> &viewport,
    double &scan_top,
    PredictionHistory &history,
    const std::optional<std::size_t> factor_limit) const {
    const Frame &frame = list_frame;
    const auto anchor = frame.anchor();
    const auto left_rect = anchor.absolute(config.left_rect);
    const auto right_rect = anchor.absolute(config.right_rect);

    // The region a cell has to lie in, in the pixels Frame::view crops by: the scroll area, clipped to the frame.
    const Rect<int> &visible = viewport;
    const auto inside_visible = [&](const Rect<double> &cell) {
        const auto mapped = anchor.mapToFrame(cell);
        return mapped.left() >= visible.left() && mapped.top() >= visible.top()  //
            && mapped.right() <= visible.right() && mapped.bottom() <= visible.bottom();
    };
    const auto fits = [&](const FactorCells &cells) {
        return inside_visible(cells.name) && inside_visible(cells.star);
    };

    // Checked before each cell is looked for, so a limited read hands the models nothing past the limit.
    const auto full = [&](const std::vector<record::Factor> &read) {
        return factor_limit.has_value() && read.size() >= factor_limit.value();
    };

    std::vector<record::Factor> factors;
    for (;;) {
        const auto current_scan_top = scan_top;
        if (full(factors)) {
            break;
        }

        // Find next row of LEFT column.
        const auto left_column_y = findRow(frame, viewport, left_rect, current_scan_top);
        if (!left_column_y) {
            break;
        }
        const auto left_cells = cellsAt(left_rect, left_column_y.value());
        if (!fits(left_cells)) {
            break;
        }
        factors.push_back(predictFactor(frame, left_cells, history));
        scan_top = left_column_y.value() + config.vertical_delta;
        if (full(factors)) {
            break;
        }

        // Find next row of RIGHT column.
        const auto right_column_y = findRow(frame, viewport, right_rect, current_scan_top);
        if (!right_column_y) {
            break;
        }
        const auto right_cells = cellsAt(right_rect, right_column_y.value());
        if (!fits(right_cells)) {
            break;
        }
        factors.push_back(predictFactor(frame, right_cells, history));
    }

    return factors;
}

std::optional<int>
FactorRowReader::findCardBelow(const Frame &list_frame, const Rect<int> &viewport, double scan_top) const {
    const auto anchor = list_frame.anchor();
    const auto column = anchor.absolute(config.left_rect);
    const int first = anchor.mapToFrame(column.topLeft().withY(scan_top)).y();
    return findCard(list_frame, viewport, column, first, viewport.bottom());
}

std::optional<double> FactorRowReader::findRow(
    const Frame &list_frame, const Rect<int> &viewport, const Rect<double> &column_rect, double scan_top) const {
    const auto anchor = list_frame.anchor();
    const auto scan_start = column_rect.topLeft().withY(scan_top);
    const int first = anchor.mapToFrame(scan_start).y();
    const auto card = findCard(
        list_frame, viewport, column_rect, first, first + anchor.scaleToPixels(config.vertical_factor_gap));
    if (!card) {
        return std::nullopt;
    }

    const auto edge = searchVertical(list_frame, config.bg_color, scan_start, config.vertical_factor_gap);
    const double card_top = anchor.mapFromFrame(Point<int>{0, card.value()}).y();
    return edge && std::abs(edge.value() - card_top) <= config.factor_card.edge_tolerance ? edge.value() : card_top;
}

std::optional<int> FactorRowReader::findCard(
    const Frame &list_frame, const Rect<int> &viewport, const Rect<double> &column_rect, int first, int end) const {
    const auto anchor = list_frame.anchor();
    const int left = std::max(anchor.mapToFrame(column_rect.topLeft()).x(), viewport.left());
    const int right = std::min(anchor.mapToFrame(column_rect.bottomRight()).x(), viewport.right());
    if (right <= left) {
        return std::nullopt;
    }
    const double min_covered = config.factor_card.min_coverage * (right - left);
    const int min_rows = anchor.scaleToPixels(config.factor_card.min_height);

    int start = std::max(first, viewport.top());
    for (int y = start; start < end && y < viewport.bottom(); y++) {
        int covered = 0;
        for (int x = left; x < right; x++) {
            if (!list_frame.isIn(config.bg_color, anchor.mapFromFrame(Point<int>{x, y}))) {
                covered++;
            }
        }
        if (covered < min_covered) {
            start = y + 1;
        } else if (y - start + 1 >= min_rows) {
            return start;
        }
    }
    return std::nullopt;
}

FactorRowReader::FactorCells FactorRowReader::cellsAt(const Rect<double> &column_rect, double top) const {
    // The offset math below only holds for ScreenStart-anchored rects. This is a structural invariant of the
    // parsed config, so a violation is a real check (not a Debug-only assert): it is caught by the recognizer's
    // per-record try/catch and degrades to a dropped record plus a log entry.
    if (!(config.factor_rank.rect.topLeft().anchor() == ScreenStart)
        || !(config.factor_rank.rect.bottomRight().anchor() == ScreenStart)
        || !(column_rect.topLeft().anchor() == ScreenStart) || !(column_rect.bottomRight().anchor() == ScreenStart)) {
        throw std::logic_error("FactorRowReader::cellsAt requires ScreenStart-anchored rects");
    }
    return {
        column_rect + Point<double>{0, top},
        config.factor_rank.rect + Point<double>{column_rect.left(), top},
    };
}

record::Factor
FactorRowReader::predictFactor(const Frame &frame, const FactorCells &cells, PredictionHistory &history) const {
    const auto factor_id = predict(factor_model, frame, cells.name, history);

    const auto factor_rank = predict(factor_rank_model, frame, cells.star, history);

    return {
        factor_id,
        factor_rank + 1,  // 1-based
    };
}

SupportCardRecognizer::SupportCardRecognizer(
    const std::filesystem::path &module_root_dir,
    const recognizer_config::SupportCardConfig &config,
    const recognizer_config::CampaignTabCommonConfig &common_config)
    : config(config)
    , common_config(common_config)
    , support_card_model(makePredictor<IndexDecoder>(module_root_dir, config.module_path, "support_card"))
    , support_card_rank_model(
          makePredictor<IndexDecoder>(module_root_dir, config.rank.module_path, "support_card_rank")) {
}

SupportCardRecognizer::SupportCardRecognizer(
    const recognizer_config::SupportCardConfig &config,
    const recognizer_config::CampaignTabCommonConfig &common_config,
    std::unique_ptr<const recognizer::Predictor<int>> support_card_model,
    std::unique_ptr<const recognizer::Predictor<int>> support_card_rank_model)
    : config(config)
    , common_config(common_config)
    , support_card_model(std::move(support_card_model))
    , support_card_rank_model(std::move(support_card_rank_model)) {
}

void SupportCardRecognizer::recognize(
    const Frame &frame, record::CharaDetailRecord &record, double &scan_top, PredictionHistory &history) const {
    const auto card_top = searchVertical(
        frame,
        common_config.loose_bg_color,  // May start from slightly above the scroll area.
        {frame.anchor().absolute(config.scan_point).x(), scan_top, ScreenStart},
        1.0);
    if (!card_top) {
        log_warning("Failed to find top of support card area.");
        return;
    }

    const auto top_offset = Point<double>{0, card_top.value()};
    const auto &anchor = frame.anchor();

    const auto id_rects = stds::transformed_inplace<std::array<Rect<double>, 6>>(
        config.rects, [&](const auto &r) { return anchor.absolute(r) + top_offset; });

    const auto rank_rects = stds::transformed_inplace<std::array<Rect<double>, 6>>(
        config.rank.rects, [&](const auto &r) { return anchor.absolute(r) + top_offset; });

    const auto id = predict(*support_card_model, frame, id_rects, history);
    const auto rank = predict(*support_card_rank_model, frame, rank_rects, history);

    std::array<record::SupportCard, 6> support_cards{};
    for (size_t i = 0; i < support_cards.size(); i++) {
        // Card levels no longer exist in the game.
        // Until the record field is deleted, fill it with a dummy value.
        constexpr auto level = 0;

        support_cards[i] = {
            id[i],
            rank[i],  // The limit-break count (0 to 4), as the model outputs it.
            level,
        };
    }

    record.support_cards = support_cards;

    scan_top = card_top.value() + config.vertical_delta;
}

FamilyTreeRecognizer::FamilyTreeRecognizer(
    const std::filesystem::path &module_root_dir,
    const recognizer_config::FamilyTreeConfig &config,
    const recognizer_config::CampaignTabCommonConfig &common_config)
    : config(config)
    , common_config(common_config)
    , character_model(makePredictor<CharaDecoder>(module_root_dir, config.module.chara, "character"))
    , character_rank_model(makePredictor<IndexDecoder>(module_root_dir, config.module.rank, "character_rank")) {
}

FamilyTreeRecognizer::FamilyTreeRecognizer(
    const recognizer_config::FamilyTreeConfig &config,
    const recognizer_config::CampaignTabCommonConfig &common_config,
    std::unique_ptr<const recognizer::Predictor<Chara>> character_model,
    std::unique_ptr<const recognizer::Predictor<int>> character_rank_model)
    : config(config)
    , common_config(common_config)
    , character_model(std::move(character_model))
    , character_rank_model(std::move(character_rank_model)) {
}

void FamilyTreeRecognizer::recognize(
    const Frame &frame, record::CharaDetailRecord &record, double &scan_top, PredictionHistory &history) const {
    const auto top = searchVertical(
        frame,
        common_config.strict_bg_color,
        {frame.anchor().absolute(config.scan_point).x(), scan_top, ScreenStart},
        1.0);
    if (!top) {
        log_warning("Failed to find top of family tree.");
        return;
    }
    const auto bottom = searchVertical(
        frame,
        config.frame_color,
        {frame.anchor().absolute(config.scan_point).x(), top.value() + config.vertical_gap, ScreenStart},
        1.0);
    if (!bottom) {
        log_warning("Failed to find bottom of family tree.");
        return;
    }
    const auto top_offset = Point<double>{0, top.value()};
    const auto frame_height = bottom.value() - top.value();
    if (frame_height > config.legacy_frame_height) {
        record.family = recognizeTree(frame, top_offset, config.legacy_icons, history);
    } else {
        record.family = recognizeTree(frame, top_offset, config.icons, history);
    }

    scan_top = bottom.value() + config.vertical_delta;
}

record::Family FamilyTreeRecognizer::recognizeTree(
    const Frame &frame,
    const Point<double> &top_offset,
    const recognizer_config::FamilyTreeIconConfig &icon_config,
    PredictionHistory &history) const {
    return {
        recognizeParent(frame, top_offset, icon_config.parent1, history),
        recognizeParent(frame, top_offset, icon_config.parent2, history),
    };
}

record::Parent FamilyTreeRecognizer::recognizeParent(
    const Frame &frame,
    const Point<double> &top_offset,
    const std::array<recognizer_config::IconSetConfig, 3> &icon_config,
    PredictionHistory &history) const {
    const std::array<Rect<double>, 3> icon_rects = {icon_config[0].chara, icon_config[1].chara, icon_config[2].chara};
    const std::array<Rect<double>, 3> rank_rects = {icon_config[0].rank, icon_config[1].rank, icon_config[2].rank};
    const auto &anchor = frame.anchor();

    const auto &mapped_icon_rects = stds::transformed_inplace<std::array<Rect<double>, 3>>(
        icon_rects, [&](const auto &r) { return anchor.absolute(r) + top_offset; });
    const auto &mapped_rank_rects = stds::transformed_inplace<std::array<Rect<double>, 3>>(
        rank_rects, [&](const auto &r) { return anchor.absolute(r) + top_offset; });

    const auto &icon = predict(*character_model, frame, mapped_icon_rects, history);
    const auto &rank = predict(*character_rank_model, frame, mapped_rank_rects, history);

    record::Parent parent{};
    parent.self = makeCharacter(icon[0], rank[0]);
    parent.parent1 = makeCharacter(icon[1], rank[1]);
    parent.parent2 = makeCharacter(icon[2], rank[2]);

    parent.rental = icon[0].rental ? std::optional<bool>(true) : std::nullopt;

    return parent;
}

record::Character FamilyTreeRecognizer::makeCharacter(const Chara &chara, int rank) const {
    record::Character character{};
    character.icon = chara.icon;
    character.character = chara.chara;
    character.card = chara.card;
    character.rank = rank;
    // chara.record_type is a raw model-head index. RecordType uses a strict JSON enum whose to_json
    // throws on an out-of-range value, so an out-of-distribution icon prediction would otherwise abort
    // serialization and discard the whole record. Clamp unknown indices to Standard instead.
    if (chara.record_type < record::Standard || chara.record_type > record::FriendInheritance) {
        log_warning("unexpected record_type index {}, falling back to Standard", chara.record_type);
        character.record_type = record::Standard;
    } else {
        character.record_type = static_cast<record::RecordType>(chara.record_type);
    }
    return character;
}

CampaignRecordRecognizer::CampaignRecordRecognizer(
    const std::filesystem::path &module_root_dir,
    const recognizer_config::CampaignRecordConfig &config,
    const recognizer_config::CampaignTabCommonConfig &common_config)
    : config(config)
    , common_config(common_config)
    , campaign_field_model(
          makePredictor<IndexDecoder>(module_root_dir, config.campaign_field.module_path, "campaign_field"))
    , fans_value_model(makePredictor<IndexDecoder>(module_root_dir, config.fans_value.module_path, "fans_value"))
    , scenario_model(makePredictor<IndexDecoder>(module_root_dir, config.scenario.module_path, "scenario"))
    , trained_date_model(
          makePredictor<DateTimeDecoder>(module_root_dir, config.trained_date.module_path, "trained_date")) {
}

CampaignRecordRecognizer::CampaignRecordRecognizer(
    const recognizer_config::CampaignRecordConfig &config,
    const recognizer_config::CampaignTabCommonConfig &common_config,
    std::unique_ptr<const recognizer::Predictor<int>> campaign_field_model,
    std::unique_ptr<const recognizer::Predictor<int>> fans_value_model,
    std::unique_ptr<const recognizer::Predictor<int>> scenario_model,
    std::unique_ptr<const recognizer::Predictor<std::string>> trained_date_model)
    : config(config)
    , common_config(common_config)
    , campaign_field_model(std::move(campaign_field_model))
    , fans_value_model(std::move(fans_value_model))
    , scenario_model(std::move(scenario_model))
    , trained_date_model(std::move(trained_date_model)) {
}

namespace {
// Class indices emitted by the `campaign_field` model. These MUST match the model's label order: if the
// model is retrained with a different ordering, update these constants (and the switch in recognize()) in
// lockstep. A stale value silently mis-stores fans/scenario/date with no compile-time or runtime signal, so
// keep the mapping here as the single, greppable source of truth.
constexpr int kCampaignFieldUnknown = 0;
constexpr int kCampaignFieldFans = 3;
constexpr int kCampaignFieldScenario = 5;
constexpr int kCampaignFieldTrainedDate = 7;
}  // namespace

void CampaignRecordRecognizer::recognize(
    const Frame &frame, record::CharaDetailRecord &record, double &scan_top, PredictionHistory &history) const {
    const auto &anchor = frame.anchor();
    const double scan_left = anchor.absolute(config.scan_point).x();
    const double bg_scan_left = anchor.absolute(config.bg_scan_point).x();

    // Find the bottom of the area to be scanned.
    const auto area_bottom_opt = findNext(frame, {bg_scan_left, scan_top});
    if (!area_bottom_opt) {
        log_warning("Failed to find bottom of campaign record area.");
        return;
    }
    const double area_bottom = area_bottom_opt.value();

    const auto &field_tops =
        findAll(frame, {scan_left, scan_top}, config.vertical_gap, area_bottom - config.vertical_gap);

    std::map<int, float> predicted_field_confidences;
    for (const auto &field_top : field_tops) {
        const auto [field_class, confidence] = predictFieldClass(frame, anchor, {0.0, field_top}, history);
        if (field_class == kCampaignFieldUnknown) {
            continue;  // Unknown (not yet supported) class.
        }
        float &best_confidence = predicted_field_confidences[field_class];
        const bool seen_before = best_confidence > 0;
        if (best_confidence >= confidence) {
            // If the previous prediction has higher confidence, use that one.
            // If the new prediction has higher confidence, allow it to overwrite the previous one.
            // This does not guarantee that incorrect fields will always be overwritten.
            continue;
        }
        if (seen_before) {
            // A field recognized more than once, now being overwritten by a higher-confidence detection:
            // fields added for a new scenario may be misrecognized as an existing class. Log only on the
            // actual overwrite, not on every rescan, to avoid spamming the log on legitimate captures.
            log_warning("Field {} found multiple times.", field_class);
        }
        best_confidence = confidence;

        switch (field_class) {
            case kCampaignFieldFans: record.fans = predictFans(frame, anchor, {0.0, field_top}, history); break;
            case kCampaignFieldScenario:
                record.scenario = predictScenario(frame, anchor, {0.0, field_top}, history);
                break;
            case kCampaignFieldTrainedDate:
                record.trained_date = predictTrainedDate(frame, anchor, {0.0, field_top}, history);
                break;
            default:  // Do nothing for the rest of the classes. If the model's label order changes, update
                      // the kCampaignField* constants above rather than adding bare cases here.
                break;
        }
    }

    if (field_tops.empty()) {
        log_warning("No campaign record fields found.");
        return;
    }
    scan_top = field_tops.back() + config.vertical_delta;
}

std::pair<int, float> CampaignRecordRecognizer::predictFieldClass(
    const Frame &frame, const FrameAnchor &anchor, const Point<double> &pos, PredictionHistory &history) const {
    return predictWithConfidence(
        *campaign_field_model, frame, anchor.absolute(config.campaign_field.rect) + pos, history);
}

int CampaignRecordRecognizer::predictFans(
    const Frame &frame, const FrameAnchor &anchor, const Point<double> &pos, PredictionHistory &history) const {
    return predict(*fans_value_model, frame, anchor.absolute(config.fans_value.rect) + pos, history);
}

record::Scenario CampaignRecordRecognizer::predictScenario(
    const Frame &frame, const FrameAnchor &anchor, const Point<double> &pos, PredictionHistory &history) const {
    return {predict(*scenario_model, frame, anchor.absolute(config.scenario.rect) + pos, history)};
}

std::string CampaignRecordRecognizer::predictTrainedDate(
    const Frame &frame, const FrameAnchor &anchor, const Point<double> &pos, PredictionHistory &history) const {
    return predict(*trained_date_model, frame, anchor.absolute(config.trained_date.rect) + pos, history);
}

std::vector<double> CampaignRecordRecognizer::findAll(
    const Frame &frame, const Point<double> &scan_top_left, double initial_gap, double bottom_limit) const {
    std::vector<double> found_tops;
    double current_top = scan_top_left.y();
    for (;;) {
        const auto &found = findNext(frame, {scan_top_left.x(), current_top + initial_gap});
        if (!found.has_value() || found.value() > bottom_limit) {
            break;
        }
        current_top = found.value();
        found_tops.push_back(current_top);
    }
    return found_tops;
}

std::optional<double> CampaignRecordRecognizer::findNext(
    const Frame &frame, const Point<double> &scan_top_left, const double max_length) const {
    return searchVertical(frame, common_config.strict_bg_color, scan_top_left, max_length);
}

RaceRecordRecognizer::RaceBlockModelSet::RaceBlockModelSet(
    const std::filesystem::path &module_root_dir, const recognizer_config::RaceBlockConfig &block_config)
    : title(makePredictor<IndexDecoder>(module_root_dir, block_config.title.module_path, "race_title"))
    // race_place has 1line and 2line variations, but since there's no need to distinguish the output, name can be the same.
    , place(makePredictor<RacePlaceDecoder>(module_root_dir, block_config.place.module_path, "race_place"))
    , weather(makePredictor<IndexDecoder>(module_root_dir, block_config.weather.module_path, "race_weather"))
    , strategy(makePredictor<IndexDecoder>(module_root_dir, block_config.strategy.module_path, "race_strategy"))
    , turn(makePredictor<IndexDecoder>(module_root_dir, block_config.turn.module_path, "race_turn"))
    , position(makePredictor<IndexDecoder>(module_root_dir, block_config.position.module_path, "race_position")) {
}

RaceRecordRecognizer::RaceRecordRecognizer(
    const std::filesystem::path &module_root_dir,
    const recognizer_config::RaceConfig &config,
    const recognizer_config::CampaignTabCommonConfig &common_config)
    : config(config)
    , common_config(common_config)
    , models_1line(module_root_dir, config.block_1line_config)
    , models_2line(module_root_dir, config.block_2line_config) {
}

RaceRecordRecognizer::RaceBlockModelSet::RaceBlockModelSet(RaceBlockPredictors predictors)
    : title(std::move(predictors.title))
    , place(std::move(predictors.place))
    , weather(std::move(predictors.weather))
    , strategy(std::move(predictors.strategy))
    , turn(std::move(predictors.turn))
    , position(std::move(predictors.position)) {
}

RaceRecordRecognizer::RaceRecordRecognizer(
    const recognizer_config::RaceConfig &config,
    const recognizer_config::CampaignTabCommonConfig &common_config,
    RaceBlockPredictors models_1line,
    RaceBlockPredictors models_2line)
    : config(config)
    , common_config(common_config)
    , models_1line(std::move(models_1line))
    , models_2line(std::move(models_2line)) {
}

void RaceRecordRecognizer::recognize(
    const Frame &frame, record::CharaDetailRecord &record, double &scan_top, PredictionHistory &history) const {
    const auto &anchor = frame.anchor();
    const auto approx_scan_offset = anchor.absolute(config.approx_scan_point);
    const auto exact_scan_offset = anchor.absolute(config.exact_scan_point);
    const double area_bottom = anchor.absolute(common_config.area).bottom();

    std::vector<record::Race> races;
    for (;;) {
        // First, determine the exact top coordinate of the block.
        const auto block_top = findNextBlock(frame, exact_scan_offset + Point<double>{0.0, scan_top}, area_bottom);
        if (!block_top) {
            break;
        }

        // Next, determine the approximate bottom coordinate of the block.
        // Search points that avoid interference from elements within the block are only available along the edges.
        // However, the edges are rounded, which can result in inaccurate results.
        const auto approx_bottom =
            findNextGap(frame, approx_scan_offset + Point<double>{0.0, block_top.value()}, area_bottom);
        if (!approx_bottom) {
            log_warning("Failed to find approximate bottom of race block.");
            break;
        }

        // Then, determine the exact bottom coordinate of the block.
        // By starting the search from the approx bottom, elements within the block will no longer interfere.
        const auto block_bottom = findLast(frame, exact_scan_offset + Point<double>{0.0, approx_bottom.value()});
        if (!block_bottom) {
            log_warning("Failed to find bottom of race block.");
            break;
        }

        // Finally, we can recognize the block.
        const auto block_rect =
            Rect<double>{Point<double>{0.0, block_top.value()}, Point<double>{0.0, block_bottom.value()}};
        const bool is_2line = (block_bottom.value() - block_top.value()) > config.block_height_threshold;
        races.push_back(recognizeRace(
            frame,
            block_rect,
            is_2line ? models_2line : models_1line,
            is_2line ? config.block_2line_config : config.block_1line_config,
            history));

        // Proceed to the next block.
        scan_top = block_bottom.value() + config.vertical_delta;
    }

    record.races = races;
}

std::optional<double>
RaceRecordRecognizer::findNextBlock(const Frame &frame, const Point<double> &scan_top_left, const double bottom) const {
    return searchVertical(frame, common_config.strict_bg_color, scan_top_left, bottom - scan_top_left.y());
}

std::optional<double>
RaceRecordRecognizer::findNextGap(const Frame &frame, const Point<double> &scan_top_left, const double bottom) const {
    return searchVertical(frame, common_config.block_bg_color, scan_top_left, bottom - scan_top_left.y());
}

std::optional<double> RaceRecordRecognizer::findLast(const Frame &frame, const Point<double> &scan_bottom_left) const {
    return searchVertical(frame, common_config.strict_bg_color, scan_bottom_left, scan_bottom_left.y(), true);
}

record::Race RaceRecordRecognizer::recognizeRace(
    const Frame &frame,
    const Rect<double> &block_rect,
    const RaceBlockModelSet &block_models,
    const recognizer_config::RaceBlockConfig &block_config,
    PredictionHistory &history) const {
    const auto &anchor = frame.anchor();
    const auto block_top_offset = Point<double>{0, block_rect.top()};
    const auto block_bottom_offset = Point<double>{0, block_rect.bottom()};
    const auto block_center_offset = (block_top_offset + block_bottom_offset) / 2.0;

    record::Race race{};

    // Offset from the top of the block.
    race.title =
        predict(*block_models.title, frame, anchor.absolute(block_config.title.rect) + block_top_offset, history);
    race.weather =
        predict(*block_models.weather, frame, anchor.absolute(block_config.weather.rect) + block_top_offset, history);

    const auto &place =
        predict(*block_models.place, frame, anchor.absolute(block_config.place.rect) + block_top_offset, history);
    race.place = place.place;
    race.ground = place.ground;
    race.distance = place.distance;
    race.variation = place.variation;

    // Offset from the bottom of the block.
    race.strategy = predict(
        *block_models.strategy, frame, anchor.absolute(block_config.strategy.rect) + block_bottom_offset, history);
    race.turn =
        predict(*block_models.turn, frame, anchor.absolute(block_config.turn.rect) + block_bottom_offset, history);

    // Offset from the vertical-center of the block.
    race.position = predict(
                        *block_models.position,
                        frame,
                        anchor.absolute(block_config.position.rect) + block_center_offset,
                        history)
                  + 1;  // 1-based

    return race;
}

CampaignTabRecognizer::CampaignTabRecognizer(
    const std::filesystem::path &module_root_dir, const recognizer_config::CampaignTabConfig &config)
    : config(config)
    , support_card_recognizer(module_root_dir, config.support_card, config.common)
    , family_tree_recognizer(module_root_dir, config.family_tree, config.common)
    , campaign_record_recognizer(module_root_dir, config.campaign_record, config.common)
    , race_record_recognizer(module_root_dir, config.race, config.common) {
}

void CampaignTabRecognizer::recognize(
    const Frame &frame, record::CharaDetailRecord &record, PredictionHistory &history) const {
    double scan_top = frame.anchor().absolute(config.common.area).top();
    support_card_recognizer.recognize(frame, record, scan_top, history);
    family_tree_recognizer.recognize(frame, record, scan_top, history);
    campaign_record_recognizer.recognize(frame, record, scan_top, history);
    race_record_recognizer.recognize(frame, record, scan_top, history);
}

}  // namespace recognizer_impl

CharaDetailRecognizer::CharaDetailRecognizer(
    const std::string &trainer_id,
    const std::filesystem::path &assembly_root_dir,
    const std::filesystem::path &record_root_dir,
    const std::filesystem::path &module_root_dir,
    const std::shared_ptr<const recognizer_impl::FactorRowReader> &factor_rows,
    const event_util::Listener<RecordInfo> &on_recognize_ready,
    const event_util::Sender<RecordInfo> &on_recognize_completed,
    const event_util::Sender<RecordInfo> &on_recognize_failed,
    const event_util::Listener<RecordInfo> &on_update_requested,
    const event_util::Sender<RecordInfo> &on_update_completed,
    const event_util::Listener<Frame, RecordInfo, recognizer_impl::SelfFactorWindow, bool> &on_factor_probe_ready,
    const event_util::Sender<std::vector<record::Factor>, std::size_t, bool, RecordInfo> &on_factor_probe_completed,
    const event_util::Sender<std::string> &on_error,
    const recognizer_config::CharaDetailRecognizerConfig &config)
    : trainer_id(trainer_id)
    , assembly_root_dir(assembly_root_dir)
    , record_root_dir(record_root_dir)
    , module_root_dir(module_root_dir)
    , config(config)
    , factor_rows(factor_rows)
    , status_header_recognizer(module_root_dir, config.status_header)
    , skill_tab_recognizer(module_root_dir, config.skill_tab)
    , factor_tab_recognizer(module_root_dir, config.factor_tab, factor_rows)
    , campaign_tab_recognizer(module_root_dir, config.campaign_tab)
    , on_recognize_ready(on_recognize_ready)
    , on_recognize_completed(on_recognize_completed)
    , on_recognize_failed(on_recognize_failed)
    , on_update_requested(on_update_requested)
    , on_update_completed(on_update_completed)
    , on_factor_probe_ready(on_factor_probe_ready)
    , on_factor_probe_completed(on_factor_probe_completed)
    , on_error(on_error) {
    this->on_recognize_ready->listen([this](const auto &info) { this->recognize(info, false); });
    this->on_update_requested->listen([this](const auto &info) { this->recognize(info, true); });
    this->on_factor_probe_ready->listen(
        [this](const auto &frame, const auto &info, const auto &window, bool cue_owed) {
            this->probe(frame, info, window, cue_owed);
        });
}

void CharaDetailRecognizer::probe(
    const Frame &frame, const RecordInfo &raw_info, const recognizer_impl::SelfFactorWindow &window, bool cue_owed)
    const {
    vlog_debug(raw_info.record_id, raw_info.record_type.has_value());

    // This runs on the recognizer event-runner thread, whose runner already contains a throwing listener
    // around the single event (SingleThreadMultiEventRunnerImpl in util/event_util.h, plus the backstop in
    // EventRunnerThread::run), so an escape costs this event and not the process. Contain it here anyway:
    // the runner's arm logs one generic line that names no record_id and cannot tell a deliberate stop()
    // cancellation from a real failure, which is the distinction drawn below.
    try {
        const auto self_factors = factor_rows->visibleSelfPrefix(frame, window);

        // The limit the read stopped at and `cue_owed` are forwarded exactly as received: this path recognizes
        // factors, it neither judges exits nor decides what counts as a duplicate. The message states from the
        // limit whether the list is shorter than it (messages::factorProbe); the limit itself is not sent. The
        // session is forwarded as received too, so the result names the attempt it was taken in.
        on_factor_probe_completed->send(self_factors, window.factor_limit, cue_owed, raw_info);
    } catch (...) {
        // One arm on purpose: WinRT/ONNX exceptions do not derive from std::exception, and without an arm
        // that catches them too they would pass this handler and be reported by the runner as an unknown
        // exception, losing the record_id and the abort/failure split (EventRunnerThread::run carries the
        // same pair of arms for that reason). describeCurrentFailure() does the type matching.
        const auto failure = error_util::describeCurrentFailure();
        if (failure.aborted) {
            // Not a defect: stop() cancels an in-flight inference by design (see
            // native/wasm/wasm_inference_bridge.h), and dropping this probe is that cancellation working.
            // Keep it out of the error stream so a real probe failure stays visible there.
            log_info("probe aborted for record_id={}: {}", raw_info.record_id, failure.message);
        } else {
            log_error("probe failed for record_id={}: {}", raw_info.record_id, failure.message);
        }
    }
}

void CharaDetailRecognizer::recognize(const RecordInfo &raw_info, bool isUpdateMode) const {
    vlog_debug(raw_info.record_id, raw_info.record_type.has_value(), isUpdateMode);

    // This runs on the recognizer event-runner thread, whose runner contains a throwing listener around the
    // single event (SingleThreadMultiEventRunnerImpl in util/event_util.h), so the next queued record runs
    // either way. Frame::open / json_util::read/write / copy_file all throw on a missing or corrupt record
    // file; contain that here so the drop is reported against its record_id and a stop() cancellation is
    // not logged as an error, neither of which the runner's generic arm can do.
    try {
        // A new record is still being assembled; a re-recognized one is already in the store (see the constructor).
        const auto record_dir = (isUpdateMode ? record_root_dir : assembly_root_dir) / raw_info.record_id;
        // record.json is the app's: only Dart writes it, and the recognizer only reads it (record_type recovery
        // and the update-mode metadata). The recognizer's result goes to recognized.json, which the app composes
        // into record.json.
        const auto record_path = record_dir / "record.json";
        const auto recognized_path = record_dir / "recognized.json";
        auto record_info = raw_info;

        // Load the existing record.json at most once and reuse it: both the record_type recovery below and the
        // update-mode metadata copy read the same file. Reading twice wastes a full decode and could observe two
        // different states if a writer raced between the reads.
        std::optional<record::CharaDetailRecord> cached_old_record;
        const auto loadOldRecord = [&]() -> const record::CharaDetailRecord & {
            if (!cached_old_record) {
                cached_old_record = json_util::read(record_path).get<record::CharaDetailRecord>();
            }
            return *cached_old_record;
        };

        if (!record_info.record_type.has_value()) {
            // assert_ is a no-op in Release; check for real. Without the existing record.json the record_type
            // cannot be recovered, so the record cannot be recognized. Throw a failure that names the cause
            // rather than falling through to json_util::read, and let the catch below report it like any other
            // failed recognize: an update request (the Windows regeneration and wasm updateRecord send no
            // record_type) reaches on_error with its record_id, a capture request is logged only.
            if (!std::filesystem::exists(record_path)) {
                throw std::runtime_error("record.json not found, cannot resolve record_type");
            }
            record_info.record_type = loadOldRecord().metadata.record_type.value_or(record::RecordType::Standard);
        }

        const auto &skill_frame = Frame::open(record_dir / "skill.png");
        const auto &factor_frame = Frame::open(record_dir / "factor.png");
        const auto &campaign_frame = Frame::open(record_dir / "campaign.png");

        // The capture's resize facts, written by the stitcher into each tab image's side JSON and copied into
        // prediction.json as they are. They describe the capture, not this recognition, so a re-recognition
        // copies the same values again. Null for a side JSON without them (a record stitched without them).
        const auto frameResizeOf = [&](const char *stem) {
            const auto info = json_util::read((record_dir / stem).replace_extension(".json"));
            const auto found = info.find("frame_resize");
            return found != info.end() ? *found : json_util::Json(nullptr);
        };
        const json_util::Json frame_resize{
            {"skill", frameResizeOf("skill")},
            {"factor", frameResizeOf("factor")},
            {"campaign", frameResizeOf("campaign")},
        };

        recognizer_impl::PredictionHistory status_header_history;
        recognizer_impl::PredictionHistory skill_tab_history;
        recognizer_impl::PredictionHistory factor_tab_history;
        recognizer_impl::PredictionHistory campaign_tab_history;

        recognizer_impl::CropInfo crop_info{};

        auto started = std::chrono::steady_clock::now();

        const auto now = chrono_util::local_now();
        const auto utc_now = chrono_util::to_datetime_string(now);
        const auto timestamp = chrono_util::to_timestamp(now);

        record::CharaDetailRecord record{};

        status_header_recognizer.recognize(skill_frame, record_info, record, status_header_history);
        skill_tab_recognizer.recognize(skill_frame, record_info, record, skill_tab_history);
        factor_tab_recognizer.recognize(factor_frame, record_info, record, crop_info, factor_tab_history);
        campaign_tab_recognizer.recognize(campaign_frame, record, campaign_tab_history);

        const auto version_info =
            json_util::read(module_root_dir / "version_info.json").get<recognizer_impl::VersionInfo>();

        if (isUpdateMode) {
            record.metadata = loadOldRecord().metadata;
            record.metadata.format_version = record::kRecordFormatVersion;
            record.metadata.recognizer_version = version_info.recognizer_version;

            std::filesystem::copy_file(
                record_path,
                record_dir / ("record_" + std::to_string(timestamp) + ".json"),
                std::filesystem::copy_options::overwrite_existing);
        } else {
            // A friend's record has no recoverable owner trainer id, so attribute it to the
            // unknown-owner sentinel instead of the capturing player's id.
            const auto &owner_trainer_id =
                record::isFriend(record_info.record_type.value()) ? record::kUnknownTrainerId : trainer_id;
            record.metadata = {
                record::kRecordFormatVersion,
                version_info.region,
                {record_info.record_id},
                owner_trainer_id,
                utc_now,
                version_info.recognizer_version,
                "active",
                (!record.races.empty() ? record.races.front().strategy : 0),
                std::nullopt,
                record_info.record_type,
            };
        }

        auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
        vlog_debug(elapsed);

        json_util::write(
            record_dir / "prediction.json",
            {
                {"status_header", status_header_history.toJson()},
                {"skill_tab", skill_tab_history.toJson()},
                {"factor_tab", factor_tab_history.toJson()},
                {"campaign_tab", campaign_tab_history.toJson()},
                {"frame_resize", frame_resize},
                {"factor_tab_alignment",
                 crop_info.factor_list_alignment.has_value() ? json_util::Json(crop_info.factor_list_alignment.value())
                                                             : json_util::Json(nullptr)},
            },
            4);

        // recognizeTrainee leaves crop_info.trainee_icon empty when the reference point is not found; a
        // degenerate rect would make view() throw OOB and drop the whole (otherwise valid) record below.
        if (!crop_info.trainee_icon.empty()) {
            factor_frame.view(crop_info.trainee_icon.margined(0.0037, 0.0120, 0.0037, 0.0018))
                .save(record_dir / "trainee.jpg");
        } else {
            log_warning("trainee icon crop is empty; skipping trainee.jpg for record_id={}", raw_info.record_id);
        }

        // Write recognized.json last so its presence implies the sidecars (prediction.json, trainee.jpg) are
        // already on disk; a throw in between leaves no new recognized.json behind. Replaced rather than
        // overwritten, so a crash mid-write never leaves a torn result for the app to compose into record.json.
        json_util::replace(recognized_path, record, 4);

        if (isUpdateMode) {
            on_update_completed->send(record_info);
        } else {
            // The record enters the store here, whole, in one rename: the assembly root and the store's active root
            // are on one volume (both sit under the same data root on Windows and in one MEMFS on web), so this is a
            // directory entry moving, never a copy a scan could find half-done. It fails rather than merges if a
            // directory of that id is already in the store. Only then is the record announced, so the front end
            // that picks it up from the store always finds it there.
            std::filesystem::create_directories(record_root_dir);
            std::filesystem::rename(record_dir, record_root_dir / raw_info.record_id);
            on_recognize_completed->send(record_info);
        }
    } catch (...) {
        // One arm on purpose, same as probe(): WinRT/ONNX exceptions do not derive from std::exception and
        // must be matched here too, or they reach the runner's arm and lose the classification below.
        const auto failure = error_util::describeCurrentFailure();
        if (failure.aborted) {
            // A stop() that races a full recognize() lands here, and it is the same expected cancellation
            // probe() already handles: the record is dropped on purpose, so it is not an error.
            log_info(
                "recognize aborted for record_id={} (isUpdateMode={}): {}", raw_info.record_id, isUpdateMode,
                failure.message);
        } else {
            log_error(
                "recognize failed for record_id={} (isUpdateMode={}): {}", raw_info.record_id, isUpdateMode,
                failure.message);
        }
        // The update path has a caller blocked on a terminal signal (the Dart regeneration flow, and on web the
        // worker's update window that otherwise waits out its full timeout). An abort is reported there as well,
        // deliberately: the update did not produce a record either way, and leaving the waiter to time out would
        // be worse than telling it the update did not happen.
        //
        // A new record that failed here never reaches the store, so the capture it came from has to be taken
        // again, and the user learns that only from this report. An abort is the exception: the pipeline is being
        // stopped, and the session it belonged to ends with it. The assembled directory is left where it is, for
        // diagnosis as the stitcher leaves its input; it is under the scratch root, which does not outlive the app (the
        // desktop app empties it at start, and on web it is in MEMFS).
        if (isUpdateMode) {
            on_error->send("updateRecord failed for record_id=" + raw_info.record_id + ": " + failure.message);
        } else if (!failure.aborted) {
            on_recognize_failed->send(raw_info);
        }
    }
}

}  // namespace uma::chara_detail
