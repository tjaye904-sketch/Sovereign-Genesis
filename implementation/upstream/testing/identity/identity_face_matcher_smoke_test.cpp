#include "owner_face_matcher.hpp"
#include "test_require.hpp"

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

using namespace sovereign::identity;

int main()
{
    const char* yunet = std::getenv("SOVEREIGN_FACE_YUNET_MODEL");
    const char* sface = std::getenv("SOVEREIGN_FACE_SFACE_MODEL");
    if (yunet == nullptr || sface == nullptr)
    {
        OpenCvOwnerFaceMatcher unavailable(
            "/nonexistent/face_detection_yunet.onnx",
            "/nonexistent/face_recognition_sface.onnx");
        REQUIRE(unavailable.Open() == IdentityError::StorageFailure);
        OwnerFaceFrameView malformed{};
        REQUIRE(unavailable.Analyze(malformed).error == IdentityError::InvalidArgument);
        std::cout << "identity_face_matcher_smoke_test: PASS (missing-model fail-closed path)\n";
        return 0;
    }

    OpenCvOwnerFaceMatcher matcher(yunet, sface);
    REQUIRE(matcher.Open() == IdentityError::Ok);
    REQUIRE(matcher.Ready());

    std::vector<std::uint8_t> blank_pixels(320U * 240U * 3U, 0);
    OwnerFaceFrameView blank{320, 240, 3, blank_pixels};
    const auto blank_result = matcher.Analyze(blank);
    REQUIRE(blank_result.error == IdentityError::InvalidCredential);

    OwnerFaceFrameView wrong_channels{320, 240, 1, blank_pixels};
    REQUIRE(matcher.Analyze(wrong_channels).error == IdentityError::InvalidArgument);
    OwnerFaceFrameView truncated{320, 240, 3,
        std::span<const std::uint8_t>(blank_pixels.data(), blank_pixels.size() - 1)};
    REQUIRE(matcher.Analyze(truncated).error == IdentityError::InvalidArgument);

    OwnerFaceObservation observation{};
    std::vector<float> wrong_embedding(127, 0.0F);
    REQUIRE(matcher.CosineSimilarity(wrong_embedding, observation).error ==
        IdentityError::InvalidArgument);

    std::cout << "identity_face_matcher_smoke_test: PASS (pinned models load, blank/no-face frames deny, malformed frames deny)\n";
    return 0;
}
