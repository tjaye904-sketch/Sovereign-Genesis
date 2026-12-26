#include "visual_activity_detector.hpp"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>

using sovereign::presence::VisualActivityConfig;
using sovereign::presence::VisualActivityDetector;
using sovereign::presence::VisualActivityError;
using sovereign::presence::VisualActivityFrameView;

namespace
{
constexpr std::uint32_t kWidth = 320;
constexpr std::uint32_t kHeight = 240;
constexpr std::size_t kFrameBytes =
    static_cast<std::size_t>(kWidth) * kHeight * 3;

std::vector<std::uint8_t> SolidFrame(std::uint8_t value)
{
    return std::vector<std::uint8_t>(kFrameBytes, value);
}

void PaintRectangle(
    std::vector<std::uint8_t>& frame,
    std::uint32_t x,
    std::uint32_t y,
    std::uint32_t width,
    std::uint32_t height,
    std::uint8_t value)
{
    for (std::uint32_t row = y; row < y + height; ++row)
    {
        for (std::uint32_t column = x; column < x + width; ++column)
        {
            const auto offset =
                (static_cast<std::size_t>(row) * kWidth + column) * 3;
            frame[offset] = value;
            frame[offset + 1] = value;
            frame[offset + 2] = value;
        }
    }
}

VisualActivityFrameView View(
    const std::vector<std::uint8_t>& frame,
    std::uint64_t timestamp)
{
    return {kWidth, kHeight, 3, frame, timestamp};
}
} // namespace

int main()
{
    VisualActivityConfig config;
    config.luma_difference_threshold = 24;
    config.minimum_changed_cells = 36;
    config.consecutive_motion_frames = 2;
    config.active_hold_milliseconds = 5000;

    VisualActivityDetector detector(config);
    assert(detector.Ready());
    assert(detector.RetainedSampleBytes() == 32U * 24U);

    const auto baseline = SolidFrame(0);
    auto observation = detector.Process(View(baseline, 1000));
    assert(observation.valid && !observation.activity_detected);

    const auto unchanged = detector.Process(View(baseline, 2000));
    assert(unchanged.valid && unchanged.changed_cells == 0);
    assert(!unchanged.activity_detected);

    const auto low_noise = SolidFrame(5);
    const auto noise = detector.Process(View(low_noise, 3000));
    assert(noise.valid && noise.changed_cells == 0);
    assert(!noise.activity_detected);

    auto left_activity = SolidFrame(0);
    PaintRectangle(left_activity, 0, 0, 160, 120, 255);
    const auto first_motion = detector.Process(View(left_activity, 4000));
    assert(first_motion.valid);
    assert(first_motion.changed_cells >= config.minimum_changed_cells);
    assert(first_motion.consecutive_motion_frames == 1);
    assert(!first_motion.activity_detected);

    auto right_activity = SolidFrame(0);
    PaintRectangle(right_activity, 160, 0, 160, 120, 255);
    const auto second_motion = detector.Process(View(right_activity, 5000));
    assert(second_motion.valid);
    assert(second_motion.consecutive_motion_frames == 2);
    assert(second_motion.activity_detected);

    const auto held = detector.Process(View(right_activity, 7000));
    assert(held.valid && held.activity_detected);

    const auto expired = detector.Process(View(right_activity, 10001));
    assert(expired.valid && !expired.activity_detected);

    const auto nonmonotonic = detector.Process(View(right_activity, 10000));
    assert(!nonmonotonic.valid);
    assert(nonmonotonic.error == VisualActivityError::NonMonotonicTimestamp);

    VisualActivityFrameView invalid_frame{
        kWidth, kHeight, 1, std::span<const std::uint8_t>(baseline), 11000};
    const auto invalid = detector.Process(invalid_frame);
    assert(!invalid.valid && invalid.error == VisualActivityError::InvalidFrame);

    detector.Reset();
    const auto reset_baseline = detector.Process(View(baseline, 12000));
    assert(reset_baseline.valid && !reset_baseline.activity_detected);

    VisualActivityConfig invalid_config;
    invalid_config.minimum_changed_cells = 769;
    VisualActivityDetector invalid_detector(invalid_config);
    assert(!invalid_detector.Ready());
    const auto rejected_config = invalid_detector.Process(View(baseline, 1000));
    assert(!rejected_config.valid);
    assert(rejected_config.error == VisualActivityError::InvalidConfiguration);

    std::cout << "visual_activity_detector_smoke_test: PASS "
                 "(non-identifying motion signal, noise rejection, temporal debounce, "
                 "activity hold, malformed-frame reset, monotonic clock, and 768-byte "
                 "sample-only retention; no raw-frame persistence)\n";
    return 0;
}
