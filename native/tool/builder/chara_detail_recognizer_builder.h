#pragma once

#include "builder/builder_util.h"
#include "builder/chara_detail_geometry.h"
#include "chara_detail/chara_detail_config.h"

namespace uma::tool {

using namespace uma::chara_detail::recognizer_config;

class CharaDetailRecognizerBuilder {
public:
    [[nodiscard]] CharaDetailRecognizerConfig build() const {
        return {
            statusHeader(),
            skillTab(),
            factorTab(),
            campaignTab(),
        };
    }

private:
    [[nodiscard]] std::string getModulePath(const std::string &key) const { return key + "/prediction.onnx"; }

    [[nodiscard]] StatusHeaderConfig statusHeader() const {
        constexpr auto status_top = 0.4833;
        constexpr auto status_bottom = 0.5111;
        constexpr auto status_width = 0.1037;
        return {
            {
                getModulePath("evaluation_value"),
                Rect<double>{{0.1389, 0.3722, IS}, {0.2556, 0.4000, IS}},
            },
            {
                getModulePath("status_value"),
                {
                    Rect<double>{{0.1074, status_top, IS}, {0.1074 + status_width, status_bottom, IS}},
                    Rect<double>{{0.2926, status_top, IS}, {0.2926 + status_width, status_bottom, IS}},
                    Rect<double>{{0.4778, status_top, IS}, {0.4778 + status_width, status_bottom, IS}},
                    Rect<double>{{0.6630, status_top, IS}, {0.6630 + status_width, status_bottom, IS}},
                    Rect<double>{{0.8481, status_top, IS}, {0.8481 + status_width, status_bottom, IS}},
                },
            },
            {
                getModulePath("aptitude"),
                {
                    Rect<double>{{0.3407, 0.5648, IS}, {0.3685, 0.5926, IS}},
                    Rect<double>{{0.5241, 0.5648, IS}, {0.5519, 0.5926, IS}},

                    Rect<double>{{0.3407, 0.6204, IS}, {0.3685, 0.6481, IS}},
                    Rect<double>{{0.5241, 0.6204, IS}, {0.5519, 0.6481, IS}},
                    Rect<double>{{0.7074, 0.6204, IS}, {0.7352, 0.6481, IS}},
                    Rect<double>{{0.8907, 0.6204, IS}, {0.9185, 0.6481, IS}},

                    Rect<double>{{0.3407, 0.6759, IS}, {0.3685, 0.7037, IS}},
                    Rect<double>{{0.5241, 0.6759, IS}, {0.5519, 0.7037, IS}},
                    Rect<double>{{0.7074, 0.6759, IS}, {0.7352, 0.7037, IS}},
                    Rect<double>{{0.8907, 0.6759, IS}, {0.9185, 0.7037, IS}},
                },
            },
        };
    }

    [[nodiscard]] SkillTabConfig skillTab() const {
        return {
            getModulePath("skill"),
            {{235, 235, 235}, {255, 255, 255}},
            standard_scroll_area_rect,
            {{0.1037, 0.0259, {IS, SS}}, {0.4722, 0.0537, {IS, SS}}},
            {{0.5685, 0.0259, {IS, SS}}, {0.9370, 0.0537, {IS, SS}}},
            0.9352 - 0.8444,
            0.0,
            0.9519 - 0.9148,
            {
                getModulePath("skill_level"),
                {Point<double>{0.4537, 0.0259, {IS, SS}}, Point<double>{0.4815, 0.0537, {IS, SS}}},
            },
        };
    }

    [[nodiscard]] FactorTabConfig factorTab() const {
        const double scan_top = 0.9111;
        const double top_offset = 0.9259 - scan_top;
        const double bottom_offset = 0.9537 - scan_top;
        const auto left_rect = Rect<double>{{0.2426, top_offset, {IS, SS}}, {0.5519, bottom_offset, {IS, SS}}};
        const auto right_rect = Rect<double>{{0.6259, top_offset, {IS, SS}}, {0.9352, bottom_offset, {IS, SS}}};
        return {
            getModulePath("factor"),
            Range<Color>{{235, 235, 235}, {255, 255, 255}},
            standard_scroll_area_rect,
            left_rect,
            right_rect,
            0.9852 - 0.9111,
            0.0555,
            0.0481 + 0.0056,
            factorRowGap(),
            1.3704 - 1.3111,
            {
                getModulePath("factor_rank"),
                Rect<double>{
                    {0.3315 - left_rect.left(), 0.9556 - scan_top, SS},
                    {0.4259 - left_rect.left(), 0.9833 - scan_top, SS}},
            },
            {
                {
                    getModulePath("character"),
                    Rect<double>{{0.0481, 0.9056 - scan_top, {IS, SS}}, {0.1852, 1.0426 - scan_top, {IS, SS}}},
                },
                {
                    getModulePath("character_rank"),
                    Rect<double>{{00.1296, -0.0185, {IS, SS}}, {0.1833, 0.0352, {IS, SS}}},
                },
            },
            factorBannerEdge(),
            factorCard(),
        };
    }

    // How far below its earliest place a factor row is looked for (FactorRowReader::findRow); a list ends when
    // no card starts there. The window's last pixel has to lie past the farthest real row and short of the next
    // person's heading. Measured on 3,304 stitched factor images at 16 units from 540 to 1080: at 540 the farthest
    // row starts 48 px below the row above it and the nearest heading 51 px, so this value, whose last pixel is 49,
    // has one pixel to spare on either side. At 720 the three are 62, 68 and 65 px.
    [[nodiscard]] static double factorRowGap() { return 0.018; }

    // What a factor card is, for the row search and for the check below the last list (FactorRowReader::findCard).
    // On the images above every pair of a coverage from 0.3 to 0.6 and a height from 0.005 to 0.015 reads the same
    // counts; from a height of 0.02 real cards are refused, first the ones with something drawn over all but their top
    // rows. A card covers about 0.75 to 1 of its column, because the light end of its gradient is background, and
    // compression takes single rows of it down to 0.5. The pair has to stay above a mouse pointer, which is what it
    // keeps out: at 540, three times the standard size, its widest row covers 0.27 of the column. The same pointer over
    // a card leaves about half of the column covered, so the coverage has to stay below that too.
    //
    // The scan line leaves the background on the card's first covered row on 99.6 % of 258,303 rows read, and within
    // 2 px of it wherever no pointer lies over the edge; edge_tolerance is 2 px at 540.
    [[nodiscard]] static FactorCardConfig factorCard() {
        return {
            0.4,  // min_coverage
            0.01,  // min_height
            0.004,  // edge_tolerance
        };
    }

    // The factor banner's left edge (FactorRowReader::findBanner / alignToList). On a detail dialog opened from a
    // screen without the prev/next arrows, the game draws the factor tab's list about 0.0111 * unit further left
    // (6 px at a 540 px unit) and nothing else on the dialog; the banner moves with the list, so its measured left
    // edge says where the list's cells are.
    //
    // nominal_left: measured on 35 images of the normal layout (the stitched factor image of every golden record,
    // the ten encode/scale grid rungs and two saved records; units 540 to 810), the left edge divided by the unit
    // spans 0.0417 to 0.0435 over 12 distinct (unit, edge) pairs. 0.0426 is the middle: every one of the 35 lands
    // within 1 px of round(0.0426 * unit) (5 at -1, 27 at 0, 3 at +1).
    // deadband: that 1 px is the measurement's resolution, not a shift, so a difference up to 0.0028 * unit
    // (1.5 px at 540, 2.0 at 720) reads as none. The six shifted images measured 6 px at 540 and 568, 7 px at
    // 705 and 8 px at 720.
    // search_from: the stitcher cuts the leftmost 0.0222 of the scroll area off the stitched image, so the window
    // starts 1 px (at 540) right of that cut; the saved image and the live frame then measure the same pixels. Its
    // pixel was background on every banner row of all 41 measured images, the shifted ones included.
    // search_to: about as far right of nominal_left as search_from is left of it; no banner row of any measured
    // image reached it (the largest single-row value was 38 px at an 810 px unit, against a window end of 50).
    [[nodiscard]] static BannerEdgeConfig factorBannerEdge() {
        return {
            0.0426,  // nominal_left
            0.0222 + 0.0019,  // search_from
            0.0620,  // search_to
            0.0028,  // deadband
        };
    }

    [[nodiscard]] CampaignTabConfig campaignTab() const {
        return {
            {
                standard_scroll_area_rect,
                Range<Color>{{218, 218, 218}, {248, 248, 248}},
                Range<Color>{{218, 218, 218}, {255, 255, 255}},
                Range<Color>{{248, 248, 248}, {255, 255, 255}},
            },
            supportCards(),
            familyTree(),
            campaignRecord(),
            race(),
        };
    }

    [[nodiscard]] SupportCardConfig supportCards() const {
        const double scan_top = 0.8685;

        const double icon_top = 0.8944 - scan_top;
        const double icon_bottom = 0.9889 - scan_top;

        const double label_top = 1.0204 - scan_top;
        const double label_top_friend = 0.9963 - scan_top;
        const double label_bottom = 1.0389 - scan_top;
        const double label_bottom_friend = 1.0148 - scan_top;

        return {
            getModulePath("support_card"),
            Point<double>{0.3148, 0.0000, {IS, SS}},
            {
                Rect<double>{{0.0685, icon_top, {IS, SS}}, {0.1630, icon_bottom, {IS, SS}}},
                Rect<double>{{0.2222, icon_top, {IS, SS}}, {0.3167, icon_bottom, {IS, SS}}},
                Rect<double>{{0.3741, icon_top, {IS, SS}}, {0.4685, icon_bottom, {IS, SS}}},
                Rect<double>{{0.5278, icon_top, {IS, SS}}, {0.6222, icon_bottom, {IS, SS}}},
                Rect<double>{{0.6815, icon_top, {IS, SS}}, {0.7759, icon_bottom, {IS, SS}}},
                Rect<double>{{0.8352, icon_top, {IS, SS}}, {0.9296, icon_bottom, {IS, SS}}},
            },
            {
                getModulePath("support_card_rank"),
                {
                    Rect<double>{{0.0556, label_top, {IS, SS}}, {0.1167, label_bottom, {IS, SS}}},
                    Rect<double>{{0.2093, label_top, {IS, SS}}, {0.2704, label_bottom, {IS, SS}}},
                    Rect<double>{{0.3630, label_top, {IS, SS}}, {0.4241, label_bottom, {IS, SS}}},
                    Rect<double>{{0.5148, label_top, {IS, SS}}, {0.5759, label_bottom, {IS, SS}}},
                    Rect<double>{{0.6685, label_top, {IS, SS}}, {0.7296, label_bottom, {IS, SS}}},
                    Rect<double>{{0.8222, label_top_friend, {IS, SS}}, {0.8833, label_bottom_friend, {IS, SS}}},
                },
            },
            1.0667 - 0.8685,
        };
    }

    [[nodiscard]] FamilyTreeIconConfig legacyFamilyTreeIcon() const {
        const double scan_top = 1.1130;

        const double parent_top = 1.2167 - scan_top;
        const double parent_bottom = 1.3852 - scan_top;

        const double grand_upper_top = 1.1500 - scan_top;
        const double grand_upper_bottom = 1.2648 - scan_top;

        const double grand_lower_top = 1.3074 - scan_top;
        const double grand_lower_bottom = 1.4222 - scan_top;

        const double parent_rank_top = 1.2000 - scan_top;
        const double parent_rank_bottom = 1.2685 - scan_top;

        const double grand_upper_rank_top = 1.1370 - scan_top;
        const double grand_upper_rank_bottom = 1.1815 - scan_top;

        const double grand_lower_rank_top = 1.2944 - scan_top;
        const double grand_lower_rank_bottom = 1.3389 - scan_top;

        return {
            {
                IconSetConfig{
                    Rect<double>{{0.0852, parent_top, {IS, SS}}, {0.2537, parent_bottom, {IS, SS}}},
                    Rect<double>{{0.1889, parent_rank_top, {IS, SS}}, {0.2574, parent_rank_bottom, {IS, SS}}},
                },
                IconSetConfig{
                    Rect<double>{{0.3389, grand_upper_top, {IS, SS}}, {0.4537, grand_upper_bottom, {IS, SS}}},
                    Rect<double>{{0.4111, grand_upper_rank_top, {IS, SS}}, {0.4556, grand_upper_rank_bottom, {IS, SS}}},
                },
                IconSetConfig{
                    Rect<double>{{0.3389, grand_lower_top, {IS, SS}}, {0.4537, grand_lower_bottom, {IS, SS}}},
                    Rect<double>{{0.4111, grand_lower_rank_top, {IS, SS}}, {0.4556, grand_lower_rank_bottom, {IS, SS}}},
                },
            },
            {
                IconSetConfig{
                    Rect<double>{{0.5426, parent_top, {IS, SS}}, {0.7111, parent_bottom, {IS, SS}}},
                    Rect<double>{{0.6481, parent_rank_top, {IS, SS}}, {0.7167, parent_rank_bottom, {IS, SS}}},

                },
                IconSetConfig{
                    Rect<double>{{0.7963, grand_upper_top, {IS, SS}}, {0.9111, grand_upper_bottom, {IS, SS}}},
                    Rect<double>{{0.8685, grand_upper_rank_top, {IS, SS}}, {0.9130, grand_upper_rank_bottom, {IS, SS}}},
                },
                IconSetConfig{
                    Rect<double>{{0.7963, grand_lower_top, {IS, SS}}, {0.9111, grand_lower_bottom, {IS, SS}}},
                    Rect<double>{{0.8685, grand_lower_rank_top, {IS, SS}}, {0.9130, grand_lower_rank_bottom, {IS, SS}}},
                },
            },
        };
    }

    [[nodiscard]] FamilyTreeIconConfig familyTreeIcon() const {
        const double scan_top = 1.1111;

        const double parent_top = 1.1796 - scan_top;
        const double parent_bottom = 1.3153 - scan_top;

        const double grand_top = 1.2107 - scan_top;
        const double grand_bottom = 1.3139 - scan_top;

        return {
            {
                IconSetConfig{
                    Rect<double>{{0.0699, parent_top, {IS, SS}}, {0.2074, parent_bottom, {IS, SS}}},
                    Rect<double>{{0.1556, 0.0519, {IS, SS}}, {0.2093, 0.1056, {IS, SS}}},
                },
                IconSetConfig{
                    Rect<double>{{0.2329, grand_top, {IS, SS}}, {0.3389, grand_bottom, {IS, SS}}},
                    Rect<double>{{0.2981, 0.0852, {IS, SS}}, {0.3407, 0.1278, {IS, SS}}},
                },
                IconSetConfig{
                    Rect<double>{{0.3644, grand_top, {IS, SS}}, {0.4690, grand_bottom, {IS, SS}}},
                    Rect<double>{{0.4296, 0.0852, {IS, SS}}, {0.4722, 0.1278, {IS, SS}}},
                },
            },
            {
                IconSetConfig{
                    Rect<double>{{0.5292, parent_top, {IS, SS}}, {0.6653, parent_bottom, {IS, SS}}},
                    Rect<double>{{0.6148, 0.0519, {IS, SS}}, {0.6685, 0.1056, {IS, SS}}},

                },
                IconSetConfig{
                    Rect<double>{{0.6903, grand_top, {IS, SS}}, {0.7949, grand_bottom, {IS, SS}}},
                    Rect<double>{{0.7556, 0.0852, {IS, SS}}, {0.7981, 0.1278, {IS, SS}}},
                },
                IconSetConfig{
                    Rect<double>{{0.8218, grand_top, {IS, SS}}, {0.9278, grand_bottom, {IS, SS}}},
                    Rect<double>{{0.8870, 0.0852, {IS, SS}}, {0.9296, 0.1278, {IS, SS}}},
                },
            },
        };
    }

    [[nodiscard]] FamilyTreeConfig familyTree() const {
        return {
            {
                getModulePath("character"),
                getModulePath("character_rank"),
            },
            Point<double>{0.4815, 0.0000, {IS, SS}},
            0.1852,
            {{245, 245, 245}, {255, 255, 255}},
            0.2778,
            legacyFamilyTreeIcon(),
            familyTreeIcon(),
            0.02,
        };
    }

    [[nodiscard]] CampaignRecordConfig campaignRecord() const {
        return {
            Point<double>{0.2537, 0.0000, {IS, SS}},
            Point<double>{0.2833, 0.0000, {IS, SS}},
            1.0037 - 0.9593,
            {
                getModulePath("campaign_field"),
                Rect<double>{{0.0741, 0.003, {IS, SS}}, {0.2519, 0.003 + 0.0278, {IS, SS}}},
            },
            {
                getModulePath("fans_value"),
                Rect<double>{{0.2926, 0.0, {IS, SS}}, {0.5278, 0.0278, {IS, SS}}},
            },
            {
                getModulePath("scenario"),
                Rect<double>{{0.2926, 0.0, {IS, SS}}, {0.7648, 0.0278, {IS, SS}}},
            },
            {
                getModulePath("trained_date"),
                Rect<double>{{0.2926, 0.0, {IS, SS}}, {0.5537, 0.0278, {IS, SS}}},
            },
            1.3370 - 1.2778,
        };
    }

    [[nodiscard]] RaceBlockConfig race1LineBlock() const {
        return {
            {
                getModulePath("race_title"),
                {{0.1611, 0.0111, {IS, SS}}, {0.7519, 0.0389, {IS, SS}}},
            },
            {
                getModulePath("race_place_1line"),
                {{0.0667, 0.0722, {IS, SS}}, {0.5833, 0.1000, {IS, SS}}},
            },
            {
                getModulePath("race_turn"),
                {{0.4389, -0.0463, {IS, SS}}, {0.7741, -0.0185, {IS, SS}}},
            },
            {
                getModulePath("race_position"),
                {{0.7926, -0.0704, {IS, SS}}, {0.9333, 0.0704, {IS, SS}}},

            },
            {
                getModulePath("race_strategy"),
                {{0.1852, -0.0463, {IS, SS}}, {0.2426, -0.0185, {IS, SS}}},
            },
            {
                getModulePath("race_weather"),
                {{0.5963, 0.0741, {IS, SS}}, {0.6981, 0.1019, {IS, SS}}},
            },
        };
    }

    [[nodiscard]] RaceBlockConfig race2LineBlock() const {
        return {
            {
                getModulePath("race_title"),
                {{0.1611, 0.0148, {IS, SS}}, {0.7519, 0.0426, {IS, SS}}},
            },
            {
                getModulePath("race_place_2line"),
                {{0.0685, 0.0722, {IS, SS}}, {0.5852, 0.1481, {IS, SS}}},
            },
            {
                getModulePath("race_turn"),
                {{0.4407, -0.0519, {IS, SS}}, {0.7759, -0.0241, {IS, SS}}},
            },
            {
                getModulePath("race_position"),
                {{0.7944, -0.0778, {IS, SS}}, {0.9352, 0.0630, {IS, SS}}},
            },
            {
                getModulePath("race_strategy"),
                {{0.1889, -0.0519, {IS, SS}}, {0.2463, -0.0241, {IS, SS}}},
            },
            {
                getModulePath("race_weather"),
                {{0.5963, 0.1130, {IS, SS}}, {0.6981, 0.1407, {IS, SS}}},
            },
        };
    }

    [[nodiscard]] RaceConfig race() const {
        return {
            {0.0556, 0.1500, {IS, SS}},
            {0.1678, 0.0150, {IS, SS}},
            0.0130,
            0.1944,
            race1LineBlock(),
            race2LineBlock(),
        };
    }
};

}  // namespace uma::tool
