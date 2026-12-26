#include "owner_face_matcher.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <system_error>
#include <utility>

#include <opencv2/core.hpp>
#include <opencv2/dnn.hpp>
#include <opencv2/objdetect.hpp>

namespace sovereign::identity
{

struct OpenCvOwnerFaceMatcher::Impl
{
    std::filesystem::path yunet_path;
    std::filesystem::path sface_path;
    cv::Ptr<cv::FaceDetectorYN> detector;
    cv::Ptr<cv::FaceRecognizerSF> recognizer;
    bool ready{false};
};

OpenCvOwnerFaceMatcher::OpenCvOwnerFaceMatcher(
    std::filesystem::path yunet_model,
    std::filesystem::path sface_model)
    : impl_(std::make_unique<Impl>())
{
    impl_->yunet_path = std::move(yunet_model);
    impl_->sface_path = std::move(sface_model);
}

OpenCvOwnerFaceMatcher::~OpenCvOwnerFaceMatcher() = default;

IdentityError OpenCvOwnerFaceMatcher::Open()
{
    std::lock_guard lock(mutex_);
    impl_->ready = false;
    impl_->detector.release();
    impl_->recognizer.release();

    const auto safe_model_file = [](const std::filesystem::path& path) {
        std::error_code ec;
        const auto status = std::filesystem::symlink_status(path, ec);
        return !ec && std::filesystem::is_regular_file(status) &&
            !std::filesystem::is_symlink(status);
    };
    if (!safe_model_file(impl_->yunet_path) || !safe_model_file(impl_->sface_path))
        return IdentityError::StorageFailure;

    try
    {
        impl_->detector = cv::FaceDetectorYN::create(
            impl_->yunet_path.string(), "",
            cv::Size(320, 240),
            0.90F,
            0.30F,
            5000,
            cv::dnn::DNN_BACKEND_OPENCV,
            cv::dnn::DNN_TARGET_CPU);
        impl_->recognizer = cv::FaceRecognizerSF::create(
            impl_->sface_path.string(), "",
            cv::dnn::DNN_BACKEND_OPENCV,
            cv::dnn::DNN_TARGET_CPU);
        impl_->ready = !impl_->detector.empty() && !impl_->recognizer.empty();
    }
    catch (const cv::Exception&)
    {
        impl_->detector.release();
        impl_->recognizer.release();
        impl_->ready = false;
    }
    return impl_->ready ? IdentityError::Ok : IdentityError::CryptoFailure;
}

Result<OwnerFaceObservation> OpenCvOwnerFaceMatcher::Analyze(
    const OwnerFaceFrameView& frame) const
{
    Result<OwnerFaceObservation> result;
    if (frame.width < 160 || frame.height < 120 ||
        frame.width > 1920 || frame.height > 1080 || frame.channels != 3)
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }
    const auto expected_bytes = static_cast<std::size_t>(frame.width) *
        static_cast<std::size_t>(frame.height) * 3U;
    if (frame.pixels.size() != expected_bytes)
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }

    std::lock_guard lock(mutex_);
    if (!impl_->ready || impl_->detector.empty() || impl_->recognizer.empty())
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }

    try
    {
        cv::Mat image(frame.height, frame.width, CV_8UC3,
            const_cast<std::uint8_t*>(frame.pixels.data()));
        impl_->detector->setInputSize(image.size());
        cv::Mat faces;
        impl_->detector->detect(image, faces);
        if (faces.empty() || faces.rows != 1 || faces.cols < 15)
        {
            result.error = IdentityError::InvalidCredential;
            return result;
        }

        const float x = faces.at<float>(0, 0);
        const float y = faces.at<float>(0, 1);
        const float width = faces.at<float>(0, 2);
        const float height = faces.at<float>(0, 3);
        const float confidence = faces.at<float>(0, 14);
        if (!std::isfinite(x) || !std::isfinite(y) ||
            !std::isfinite(width) || !std::isfinite(height) ||
            !std::isfinite(confidence) || confidence < 0.90F ||
            width < 64.0F || height < 64.0F ||
            x < 0.0F || y < 0.0F ||
            x + width > static_cast<float>(frame.width) ||
            y + height > static_cast<float>(frame.height))
        {
            result.error = IdentityError::InvalidCredential;
            return result;
        }

        const float right_eye_x = faces.at<float>(0, 4);
        const float right_eye_y = faces.at<float>(0, 5);
        const float left_eye_x = faces.at<float>(0, 6);
        const float left_eye_y = faces.at<float>(0, 7);
        const float nose_x = faces.at<float>(0, 8);
        const float nose_y = faces.at<float>(0, 9);
        const float eye_distance = std::abs(left_eye_x - right_eye_x);
        const float eye_mid_x = (left_eye_x + right_eye_x) * 0.5F;
        const float eye_mid_y = (left_eye_y + right_eye_y) * 0.5F;
        if (!std::isfinite(eye_distance) || eye_distance < 12.0F ||
            !std::isfinite(nose_x) || !std::isfinite(nose_y) ||
            !std::isfinite(eye_mid_x) || !std::isfinite(eye_mid_y))
        {
            result.error = IdentityError::InvalidCredential;
            return result;
        }

        cv::Mat aligned;
        impl_->recognizer->alignCrop(image, faces.row(0), aligned);
        if (aligned.empty())
        {
            result.error = IdentityError::InvalidCredential;
            return result;
        }
        cv::Mat feature;
        impl_->recognizer->feature(aligned, feature);
        if (feature.empty() || feature.total() != result.value.embedding.size() ||
            feature.type() != CV_32F || feature.channels() != 1)
        {
            result.error = IdentityError::CryptoFailure;
            return result;
        }
        const cv::Mat flat = feature.reshape(1, 1);
        for (std::size_t i = 0; i < result.value.embedding.size(); ++i)
        {
            const float component = flat.at<float>(0, static_cast<int>(i));
            if (!std::isfinite(component))
            {
                result.error = IdentityError::CryptoFailure;
                return result;
            }
            result.value.embedding[i] = component;
        }
        result.value.yaw_offset = (nose_x - eye_mid_x) / eye_distance;
        result.value.pitch_offset = (nose_y - eye_mid_y) / height;
        result.value.detection_confidence = confidence;
        result.error = IdentityError::Ok;
    }
    catch (const cv::Exception&)
    {
        result.error = IdentityError::CryptoFailure;
    }
    return result;
}

Result<double> OpenCvOwnerFaceMatcher::CosineSimilarity(
    std::span<const float> enrolled_embedding,
    const OwnerFaceObservation& observation) const
{
    Result<double> result;
    if (enrolled_embedding.size() != observation.embedding.size() ||
        !std::all_of(enrolled_embedding.begin(), enrolled_embedding.end(),
            [](float value) { return std::isfinite(value); }) ||
        !std::all_of(observation.embedding.begin(), observation.embedding.end(),
            [](float value) { return std::isfinite(value); }))
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }
    std::lock_guard lock(mutex_);
    if (!impl_->ready || impl_->recognizer.empty())
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }
    try
    {
        cv::Mat enrolled(1, static_cast<int>(enrolled_embedding.size()),
            CV_32F, const_cast<float*>(enrolled_embedding.data()));
        cv::Mat candidate(1, static_cast<int>(observation.embedding.size()),
            CV_32F, const_cast<float*>(observation.embedding.data()));
        const double score = impl_->recognizer->match(
            enrolled, candidate, cv::FaceRecognizerSF::DisType::FR_COSINE);
        if (!std::isfinite(score) || score < -1.0 || score > 1.0)
        {
            result.error = IdentityError::CryptoFailure;
            return result;
        }
        result.value = score;
        result.error = IdentityError::Ok;
    }
    catch (const cv::Exception&)
    {
        result.error = IdentityError::CryptoFailure;
    }
    return result;
}

bool OpenCvOwnerFaceMatcher::Ready() const
{
    std::lock_guard lock(mutex_);
    return impl_->ready && !impl_->detector.empty() && !impl_->recognizer.empty();
}

} // namespace sovereign::identity
