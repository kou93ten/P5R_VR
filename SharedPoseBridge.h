#pragma once

#include <cstdint>

namespace P5RVR
{
    inline constexpr const char* kSharedPoseMappingName =
        "Local\\P5R_VR_HEADSET_POSE_V1";
    inline constexpr std::uint32_t kSharedPoseMagic = 0x56523550; // "P5RV"
    inline constexpr std::uint32_t kSharedPoseVersion = 1;
    inline constexpr std::uint32_t kSharedPoseFlagOrientationQuaternion = 0x1;
    inline constexpr std::uint32_t kSharedPoseFlagEulerRadians = 0x2;
    inline constexpr std::uint32_t kSharedPoseFlagLocalTranslation = 0x4;

#pragma pack(push, 4)
    struct SharedPosePacketV1
    {
        std::uint32_t magic = 0;
        std::uint32_t version = 0;
        std::uint32_t size = 0;
        volatile std::uint32_t sequence = 0;
        std::uint32_t flags = 0;
        std::uint32_t reserved = 0;
        double timestampSeconds = 0.0;
        float orientationQuaternion[4]{};
        float yawPitchRollRadians[3]{};
        float localTranslation[3]{};
        float worldScale = 1.0f;
        std::uint32_t recenterSerial = 0;
    };
#pragma pack(pop)

    static_assert(sizeof(SharedPosePacketV1) == 80,
        "SharedPosePacketV1 layout must stay stable for the pose bridge.");
}
