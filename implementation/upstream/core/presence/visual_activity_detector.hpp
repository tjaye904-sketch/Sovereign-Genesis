#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace sovereign::presence
{

struct VisualActivityConfig
{
    std::uint8_t luma_difference_threshold{24};
    std::uint16_t minimum_changed_cells{36};
    std::uint8_t consecutive_motion_frames{2};
    std::uint64_t active_hold_milliseconds{5000};
};

enum class VisualActivityError : std::uint8_t
{
    None = 0,
    InvalidConfiguration = 1,
    InvalidFrame = 2,
    NonMonotonicTimestamp = 3
};

struct VisualActivityFrameView
{
    std::uint32_t width{0};
    std::uint32_t height{0};
    std::uint8_t channels{0};
    std::span<const std::uint8_t> bgr_pixels;
    std::uint64_t monotonic_timestamp_milliseconds{0};
};

struct VisualActivityObservation
{
    bool valid{false};
    bool activity_detected{false};
    std::uint16_t changed_cells{0};
    std::uint8_t consecutive_motion_frames{0};
    VisualActivityError error{VisualActivityError::None};
};

// Non-identifying motion signal only. This class does not classify people,
// recognize faces, retain full frames, or write any data to storage.
class VisualActivityDetector
{
public:
    static constexpr std::size_t kSampleWidth = 32;
    static constexpr std::size_t kSampleHeight = 24;
    static constexpr std::size_t kRetainedSampleBytes = kSampleWidth * kSampleHeight;

    explicit VisualActivityDetector(VisualActivityConfig config = {});

    [[nodiscard]] bool Ready() const noexcept;
    [[nodiscard]] std::size_t RetainedSampleBytes() const noexcept;
    [[nodiscard]] VisualActivityObservation Process(const VisualActivityFrameView& frame);
    void Reset() noexcept;

private:
    using Sample = std::array<std::uint8_t, kRetainedSampleBytes>;

    [[nodiscard]] Sample Downsample(const VisualActivityFrameView& frame) const noexcept;

    VisualActivityConfig config_;
    Sample previous_sample_{};
    bool ready_{false};
    bool has_previous_sample_{false};
    std::uint64_t last_timestamp_milliseconds_{0};
    std::uint64_t active_until_milliseconds_{0};
    std::uint8_t consecutive_motion_frames_{0};
};

} // namespace sovereign::presence
