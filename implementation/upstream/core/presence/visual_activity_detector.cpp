#include "visual_activity_detector.hpp"

#include <algorithm>
#include <limits>

namespace sovereign::presence
{

VisualActivityDetector::VisualActivityDetector(VisualActivityConfig config)
    : config_(config)
{
    ready_ = config_.luma_difference_threshold > 0 &&
             config_.minimum_changed_cells > 0 &&
             config_.minimum_changed_cells <= kRetainedSampleBytes &&
             config_.consecutive_motion_frames > 0 &&
             config_.active_hold_milliseconds > 0;
}

bool VisualActivityDetector::Ready() const noexcept
{
    return ready_;
}

std::size_t VisualActivityDetector::RetainedSampleBytes() const noexcept
{
    return previous_sample_.size();
}

VisualActivityDetector::Sample VisualActivityDetector::Downsample(
    const VisualActivityFrameView& frame) const noexcept
{
    Sample sample{};
    for (std::size_t y = 0; y < kSampleHeight; ++y)
    {
        const auto source_y = std::min<std::size_t>(
            frame.height - 1,
            ((2 * y + 1) * static_cast<std::size_t>(frame.height)) /
                (2 * kSampleHeight));
        for (std::size_t x = 0; x < kSampleWidth; ++x)
        {
            const auto source_x = std::min<std::size_t>(
                frame.width - 1,
                ((2 * x + 1) * static_cast<std::size_t>(frame.width)) /
                    (2 * kSampleWidth));
            const auto offset = (source_y * frame.width + source_x) * 3;
            const std::uint32_t blue = frame.bgr_pixels[offset];
            const std::uint32_t green = frame.bgr_pixels[offset + 1];
            const std::uint32_t red = frame.bgr_pixels[offset + 2];
            const auto luma = static_cast<std::uint8_t>(
                (29U * blue + 150U * green + 77U * red + 128U) >> 8U);
            sample[y * kSampleWidth + x] = luma;
        }
    }
    return sample;
}

VisualActivityObservation VisualActivityDetector::Process(
    const VisualActivityFrameView& frame)
{
    VisualActivityObservation observation;
    if (!ready_)
    {
        observation.error = VisualActivityError::InvalidConfiguration;
        return observation;
    }

    if (frame.width < kSampleWidth || frame.height < kSampleHeight ||
        frame.width > 4096 || frame.height > 4096 || frame.channels != 3 ||
        frame.monotonic_timestamp_milliseconds == 0 ||
        frame.bgr_pixels.size() !=
            static_cast<std::size_t>(frame.width) * frame.height * frame.channels)
    {
        Reset();
        observation.error = VisualActivityError::InvalidFrame;
        return observation;
    }

    if (has_previous_sample_ &&
        frame.monotonic_timestamp_milliseconds <= last_timestamp_milliseconds_)
    {
        Reset();
        observation.error = VisualActivityError::NonMonotonicTimestamp;
        return observation;
    }

    const auto sample = Downsample(frame);
    observation.valid = true;
    if (!has_previous_sample_)
    {
        previous_sample_ = sample;
        has_previous_sample_ = true;
        last_timestamp_milliseconds_ = frame.monotonic_timestamp_milliseconds;
        return observation;
    }

    for (std::size_t index = 0; index < sample.size(); ++index)
    {
        const int difference = static_cast<int>(sample[index]) -
                               static_cast<int>(previous_sample_[index]);
        if (static_cast<unsigned int>(difference < 0 ? -difference : difference) >=
            config_.luma_difference_threshold)
        {
            ++observation.changed_cells;
        }
    }

    previous_sample_ = sample;
    last_timestamp_milliseconds_ = frame.monotonic_timestamp_milliseconds;

    if (observation.changed_cells >= config_.minimum_changed_cells)
    {
        if (consecutive_motion_frames_ < std::numeric_limits<std::uint8_t>::max())
            ++consecutive_motion_frames_;
    }
    else
    {
        consecutive_motion_frames_ = 0;
    }

    if (consecutive_motion_frames_ >= config_.consecutive_motion_frames)
    {
        const auto now = frame.monotonic_timestamp_milliseconds;
        active_until_milliseconds_ =
            now > std::numeric_limits<std::uint64_t>::max() - config_.active_hold_milliseconds
                ? std::numeric_limits<std::uint64_t>::max()
                : now + config_.active_hold_milliseconds;
    }

    observation.consecutive_motion_frames = consecutive_motion_frames_;
    observation.activity_detected =
        active_until_milliseconds_ != 0 &&
        frame.monotonic_timestamp_milliseconds <= active_until_milliseconds_;
    return observation;
}

void VisualActivityDetector::Reset() noexcept
{
    previous_sample_.fill(0);
    has_previous_sample_ = false;
    last_timestamp_milliseconds_ = 0;
    active_until_milliseconds_ = 0;
    consecutive_motion_frames_ = 0;
}

} // namespace sovereign::presence
