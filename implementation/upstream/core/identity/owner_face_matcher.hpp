#pragma once

#include "identity_types.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

namespace sovereign::identity
{

struct OwnerFaceFrameView
{
    int width{0};
    int height{0};
    int channels{0}; // BGR8
    std::span<const std::uint8_t> pixels;
};

struct OwnerFaceObservation
{
    std::array<float, 128> embedding{};
    float yaw_offset{0.0F};
    float pitch_offset{0.0F};
    float detection_confidence{0.0F};
};

class OwnerFaceMatcher
{
public:
    virtual ~OwnerFaceMatcher() = default;
    [[nodiscard]] virtual IdentityError Open() = 0;
    [[nodiscard]] virtual Result<OwnerFaceObservation> Analyze(
        const OwnerFaceFrameView& frame) const = 0;
    [[nodiscard]] virtual Result<double> CosineSimilarity(
        std::span<const float> enrolled_embedding,
        const OwnerFaceObservation& observation) const = 0;
    [[nodiscard]] virtual bool Ready() const = 0;
};

// Local CPU-only YuNet + SFace inference. No frame or embedding is retained
// beyond the returned observation; callers own and clear transient buffers.
class OpenCvOwnerFaceMatcher final : public OwnerFaceMatcher
{
public:
    static constexpr const char* kModelVersion = "opencv-zoo-sface-2021dec";

    OpenCvOwnerFaceMatcher(
        std::filesystem::path yunet_model,
        std::filesystem::path sface_model);
    ~OpenCvOwnerFaceMatcher();

    OpenCvOwnerFaceMatcher(const OpenCvOwnerFaceMatcher&) = delete;
    OpenCvOwnerFaceMatcher& operator=(const OpenCvOwnerFaceMatcher&) = delete;

    [[nodiscard]] IdentityError Open() override;
    [[nodiscard]] Result<OwnerFaceObservation> Analyze(
        const OwnerFaceFrameView& frame) const override;
    [[nodiscard]] Result<double> CosineSimilarity(
        std::span<const float> enrolled_embedding,
        const OwnerFaceObservation& observation) const override;
    [[nodiscard]] bool Ready() const override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    mutable std::mutex mutex_;
};

} // namespace sovereign::identity
