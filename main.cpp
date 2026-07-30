#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define XR_USE_GRAPHICS_API_D3D11
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <dxgi1_4.h>

#include "DebugLog.h"
#include "MinHook.h"
#include "SharedPoseBridge.h"

#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

namespace
{
    constexpr const char* kBuildId =
        "KAI_TOP_LEVEL_CAMERA_VISIBILITY_COORDINATOR_17B160_IN_PROCESS_OPENXR_REAL_HMD_CENTER_POSE_RECENTERED_TO_UPSTREAM_CAMERA_SOURCE_MONO_ONLY_6DOF_YAW_AWARE_TRACKING_SPACE_POSITION_SCALE_FIXES_90_FORWARD_BACK_TRANSLATION_AND_PRESERVES_0_180_FORWARD_BACK_TRANSLATION_NO_HEADSET_LOCAL_POSITION_ROTATION_NO_STEREO_DIAGNOSTICS_NO_F9_STEREO_NO_EYE_UV_SHIFT_NO_RUNTIME_EYE_SEPARATION_NO_STARTUP_WARMUP_TRACK_VALID_HEADSET_POSE_IMMEDIATELY_DEFAULT_CAMERA_START_LOCAL_Z_OFFSET_PLUS_100_F6_CLOSER_F7_FARTHER_STEP_50_DEPTH_TRANSLATION_SIGN_FIXED_DEPTH_SCALE_350_TRANSLATION_USES_NATIVE_CAMERA_BASIS_BEFORE_HEAD_YAW_NO_SIMULATED_CAMERA_FALLBACK_NATIVE_CAMERA_WHEN_NO_VALID_HEADSET_POSE_MONO_FUSED_HEADSET_GAME_COPY_FULL_SOURCE_NO_UV_CROP_ZOOM_1_00_DEFAULT_HORIZONTAL_LEFT_RIGHT_FOV_SCALE_0_925_F4_SQUEEZE_F5_MOVE_APART_VERTICAL_TOP_BOTTOM_FOV_SCALE_0_850_PAGEUP_PAGEDOWN_NO_INSERT_DELETE_F8_RECENTER_SDR_UNORM_RTV_NO_DOUBLE_SRGB_GAMMA_RUNTIME_SWAPCHAIN_IMAGES_CENTER_COPY_FALLBACK_HDR_MSAA_GUARDS_F10_SOFT_STOP_NO_DLL_UNLOAD_GAME_D3D11_MATCHED_LOCAL_STAGE_SPACES_SHARED_POSE_BRIDGE_OPTIONAL_QUATERNION_SOURCE_MATRIX_EXACT_RESTORE_NO_LEGACY_PROBES_2026-07-30_PPPPPPPPPPPPPPP";
    constexpr const char* kPoseProviderName =
        "HEADSET_POSE_PROVIDER_INTERFACE";
    constexpr const char* kPoseProviderBackendName =
        "NO_VALID_HEADSET_POSE_NATIVE_GAME_CAMERA";
    constexpr const char* kSharedPoseBackendName =
        "SHARED_MEMORY_HEADSET_POSE_BRIDGE_V1";
    constexpr const char* kOpenXRHeadPoseBackendName =
        "IN_PROCESS_OPENXR_LOCATED_VIEW_CENTER_POSE_RECENTERED";
    constexpr const char* kOpenXRBackendName =
        "IN_PROCESS_OPENXR_CONTINUOUS_PROJECTION_LAYER_UNTIL_SHUTDOWN_FULL_EYE_GAME_BACKBUFFER_COPY_TO_RUNTIME_SWAPCHAIN_IMAGES_WITH_FULL_SOURCE_NO_UV_CROP_HDR_MSAA_GUARDS_GAME_D3D11_MATCHED";
    constexpr const char* kSharedPoseMappingName =
        P5RVR::kSharedPoseMappingName;

    constexpr uintptr_t kSceneListCoordinatorOffset = 0x17B160;
    constexpr uintptr_t kSceneListTopLevelFrameStateOffset = 0x252E320;
    constexpr uintptr_t kUpstreamCameraManagerSlotsOffset = 0x90;
    constexpr uintptr_t kUpstreamWholeCameraManagerSourcePointerOffset = 0x10;
    constexpr uintptr_t kActiveCameraBuilderSourceMatrixOffset = 0x20;
    constexpr int kUpstreamCameraManagerCount = 2;

    constexpr DWORD kSimWarmupMs = 0;
    constexpr DWORD kContinuousPoseRampMs = 2000;
    constexpr DWORD kContinuousYawPeriodMs = 14000;
    constexpr DWORD kContinuousPitchPeriodMs = 11000;
    constexpr DWORD kContinuousRollPeriodMs = 17000;
    constexpr DWORD kContinuousTranslationXPeriodMs = 13000;
    constexpr DWORD kContinuousTranslationYPeriodMs = 19000;
    constexpr DWORD kContinuousTranslationZPeriodMs = 15000;
    constexpr float kContinuousYawAmplitudeDegrees = 35.0f;
    constexpr float kContinuousPitchAmplitudeDegrees = 12.0f;
    constexpr float kContinuousRollAmplitudeDegrees = 8.0f;
    constexpr float kContinuousTranslationXAmplitudeUnits = 90.0f;
    constexpr float kContinuousTranslationYAmplitudeUnits = 60.0f;
    constexpr float kContinuousTranslationZAmplitudeUnits = 90.0f;
    constexpr float kPi = 3.14159265358979323846f;
    constexpr std::uint32_t kSharedPoseMagic = P5RVR::kSharedPoseMagic;
    constexpr std::uint32_t kSharedPoseVersion = P5RVR::kSharedPoseVersion;
    constexpr std::uint32_t kSharedPoseFlagOrientationQuaternion =
        P5RVR::kSharedPoseFlagOrientationQuaternion;
    constexpr std::uint32_t kSharedPoseFlagEulerRadians =
        P5RVR::kSharedPoseFlagEulerRadians;
    constexpr std::uint32_t kSharedPoseFlagLocalTranslation =
        P5RVR::kSharedPoseFlagLocalTranslation;
    constexpr DWORD kSharedPoseReconnectIntervalMs = 1000;
    constexpr DWORD kOpenXRSystemRetryIntervalMs = 2000;
    constexpr DWORD kOpenXRSessionRetryIntervalMs = 1000;
    constexpr LONG kOpenXRSystemUnavailableVerboseAttempts = 3;
    constexpr LONG kOpenXRSystemUnavailablePeriodicAttempts = 10;
    constexpr std::uint32_t kOpenXRStereoEyeCount = 2;
    constexpr std::uint32_t kOpenXRSwapchainImageCapacity = 16;
    constexpr XrDuration kOpenXRSwapchainImageWaitTimeoutNs = 5 * 1000 * 1000;
    constexpr bool kOpenXRBeginSessionEnabled = false;
    constexpr bool kOpenXRKeepDiagnosticSessionAlive = true;
    constexpr bool kOpenXRTransientSingleEmptyFrameProbeEnabled = true;
    constexpr bool kOpenXRSubmitProjectionFramesUntilShutdown = true;
    constexpr bool kF10SoftStopWithoutDllUnload = true;
    constexpr bool kOpenXRUseSDRUnormRTVForGameFrameBlit = true;
    constexpr bool kOpenXRUseLocatedViewPoseAsCameraPose = true;
    constexpr bool kOpenXRUseMonoscopicProjectionPoseForCopiedGameFrame = true;
    constexpr bool kOpenXRUseAspectFillForGameFrameBlit = false;
    constexpr float kOpenXRHeadTranslationWorldScale = 100.0f;
    constexpr float kOpenXRHeadDepthTranslationWorldScale = 350.0f;
    constexpr float kOpenXRCameraStartLocalZOffsetDefaultUnits = 100.0f;
    constexpr LONG kOpenXRCameraStartLocalZOffsetStepMicroUnits = 50000000;
    constexpr float kOpenXRCameraStartLocalZOffsetMicroScale = 1000000.0f;
    constexpr float kOpenXRHeadsetViewFillZoom = 1.00f;
    constexpr LONG kOpenXRProjectionFovScaleDefaultMicro = 925000;
    constexpr LONG kOpenXRProjectionFovScaleStepMicro = 25000;
    constexpr LONG kOpenXRProjectionFovScaleMinMicro = 250000;
    constexpr LONG kOpenXRProjectionFovScaleMaxMicro = 2000000;
    constexpr float kOpenXRProjectionFovScaleMicroScale = 1000000.0f;
    constexpr LONG kOpenXRProjectionTopFovScaleDefaultMicro = 850000;
    constexpr LONG kOpenXRProjectionBottomFovScaleDefaultMicro = 850000;
    constexpr LONG kOpenXRProjectionVerticalFovScaleStepMicro = 25000;
    constexpr LONG kOpenXRProjectionVerticalFovScaleMinMicro = 250000;
    constexpr LONG kOpenXRProjectionVerticalFovScaleMaxMicro = 2000000;
    constexpr LONG kOpenXRHeldDiagnosticProjectionFrameTarget = 600;

    using SceneListCoordinatorFn = void(__fastcall*)();
    using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
    using SharedPosePacketV1 = P5RVR::SharedPosePacketV1;

    HMODULE gDllModule = nullptr;
    volatile LONG gRunning = 1;
    volatile LONG gCoordinatorCalls = 0;
    volatile LONG gCoordinatorYawWrites = 0;
    volatile LONG gCoordinatorYawRestores = 0;
    volatile LONG gCoordinatorYawSuperseded = 0;
    volatile LONG gCoordinatorYawFailures = 0;
    volatile LONG gCoordinatorYawLogs = 0;
    volatile LONG gCoordinatorYawLastBucket = -1;
    volatile LONG gCoordinatorYawBusy = 0;
    volatile LONG gPoseProviderSamples = 0;
    volatile LONG gPoseProviderFailures = 0;
    volatile LONG gSharedPoseSamples = 0;
    volatile LONG gSharedPoseFallbackSamples = 0;
    volatile LONG gSharedPoseInvalidSamples = 0;
    volatile LONG gSharedPoseConnectAttempts = 0;
    volatile LONG gSharedPoseConnectSuccesses = 0;
    volatile LONG gSharedPoseConnectBusy = 0;
    volatile LONG gOpenXRHeadPoseSeq = 0;
    volatile LONG gOpenXRHeadPoseSamples = 0;
    volatile LONG gOpenXRHeadPoseInvalidSamples = 0;
    volatile LONG gOpenXRHeadPoseRecenterRequests = 1;
    volatile LONG gOpenXRHeadPoseRecenterSerial = 0;
    volatile LONG gOpenXRCameraStartLocalZOffsetMicroUnits =
        static_cast<LONG>(
            kOpenXRCameraStartLocalZOffsetDefaultUnits *
            kOpenXRCameraStartLocalZOffsetMicroScale);
    volatile LONG gOpenXRProjectionFovScaleMicro =
        kOpenXRProjectionFovScaleDefaultMicro;
    volatile LONG gOpenXRProjectionTopFovScaleMicro =
        kOpenXRProjectionTopFovScaleDefaultMicro;
    volatile LONG gOpenXRProjectionBottomFovScaleMicro =
        kOpenXRProjectionBottomFovScaleDefaultMicro;
    volatile LONG gGameD3D11PresentCalls = 0;
    volatile LONG gGameD3D11DeviceLogs = 0;
    volatile LONG gLastPhase = -1;
    ULONGLONG gSimYawStartMs = 0;
    ULONGLONG gLastSharedPoseConnectAttemptMs = 0;
    HANDLE gSharedPoseMapping = nullptr;
    const void* gSharedPoseView = nullptr;
    XrInstance gOpenXRInstance = XR_NULL_HANDLE;
    XrSystemId gOpenXRSystemId = XR_NULL_SYSTEM_ID;
    XrSession gOpenXRSession = XR_NULL_HANDLE;
    XrSessionState gOpenXRSessionState = XR_SESSION_STATE_UNKNOWN;
    XrSpace gOpenXRLocalSpace = XR_NULL_HANDLE;
    XrSpace gOpenXRStageSpace = XR_NULL_HANDLE;
    XrEnvironmentBlendMode gOpenXREnvironmentBlendMode =
        XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    bool gOpenXREnvironmentBlendModeValid = false;
    XrTime gOpenXRLastPredictedDisplayTime = 0;
    XrDuration gOpenXRLastPredictedDisplayPeriod = 0;
    bool gOpenXRLastShouldRender = false;
    bool gOpenXRPrimaryStereoViewConfigValid = false;
    std::uint32_t gOpenXRPrimaryStereoViewCount = 0;
    std::uint32_t gOpenXREyeRecommendedWidth = 0;
    std::uint32_t gOpenXREyeRecommendedHeight = 0;
    std::uint32_t gOpenXREyeRecommendedSamples = 0;
    std::uint32_t gOpenXREyeMaxSamples = 0;
    std::uint32_t gOpenXRPlannedSwapchainSamples = 0;
    std::int64_t gOpenXRSelectedColorSwapchainFormat = 0;
    bool gOpenXRSelectedColorSwapchainFormatValid = false;
    XrSwapchain gOpenXRColorSwapchains[kOpenXRStereoEyeCount]{
        XR_NULL_HANDLE,
        XR_NULL_HANDLE
    };
    std::uint32_t gOpenXRColorSwapchainImageCounts[kOpenXRStereoEyeCount]{};
    ID3D11Texture2D*
        gOpenXRColorSwapchainImageTextures[kOpenXRStereoEyeCount]
                                            [kOpenXRSwapchainImageCapacity]{};
    bool gOpenXRColorSwapchainsReady = false;
    bool gOpenXRColorSwapchainsEverReady = false;
    ID3D11Device* gOpenXRBridgeD3D11Device = nullptr;
    ID3D11DeviceContext* gOpenXRBridgeImmediateContext = nullptr;
    ID3D11Texture2D* gOpenXRBridgeEyeTextures[kOpenXRStereoEyeCount]{};
    ID3D11Texture2D* gOpenXRBridgeReadbackTextures[kOpenXRStereoEyeCount]{};
    ID3D11RenderTargetView* gOpenXRBridgeEyeRTVs[kOpenXRStereoEyeCount]{};
    ID3D11ShaderResourceView* gOpenXRBridgeEyeSRVs[kOpenXRStereoEyeCount]{};
    bool gOpenXRBridgeResourcesReady = false;
    bool gOpenXRBridgeResourcesEverReady = false;
    DXGI_FORMAT gGameSwapChainFormat = DXGI_FORMAT_UNKNOWN;
    DXGI_SAMPLE_DESC gGameSwapChainSampleDesc{};
    DXGI_SWAP_EFFECT gGameSwapChainSwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    DXGI_COLOR_SPACE_TYPE gGameSwapChainColorSpace =
        DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    UINT gGameSwapChainBufferCount = 0;
    UINT gGameSwapChainFlags = 0;
    bool gGameSwapChainDescValid = false;
    bool gGameSwapChainColorSpaceValid = false;
    bool gGameSwapChainHDRLikely = false;
    LUID gOpenXRD3D11RequiredAdapterLuid{};
    D3D_FEATURE_LEVEL gOpenXRD3D11RequiredMinFeatureLevel =
        static_cast<D3D_FEATURE_LEVEL>(0);
    bool gOpenXRD3D11RequirementsValid = false;
    bool gOpenXRD3D11ExtensionAvailable = false;
    bool gOpenXRD3D11ExtensionEnabled = false;
    ID3D11Device* gGameD3D11DeviceForOpenXRSession = nullptr;
    ULONGLONG gLastOpenXRInitializeAttemptMs = 0;
    ULONGLONG gLastGameD3D11SessionAttemptMs = 0;
    volatile LONG gOpenXRInitializeBusy = 0;
    volatile LONG gOpenXRInitializeAttempts = 0;
    volatile LONG gOpenXRInitializeFailures = 0;
    volatile LONG gOpenXRSystemUnavailableFailures = 0;
    volatile LONG gOpenXRSessionCreateBusy = 0;
    volatile LONG gOpenXRSessionCreateAttempts = 0;
    volatile LONG gOpenXREventPolls = 0;
    volatile LONG gOpenXREventLogs = 0;
    volatile LONG gOpenXREventFailures = 0;
    volatile LONG gOpenXRSessionStateChanges = 0;
    volatile LONG gOpenXRSessionBegun = 0;
    volatile LONG gOpenXRBeginSessionAttempts = 0;
    volatile LONG gOpenXRBeginSessionDeferrals = 0;
    volatile LONG gOpenXRBeginSessionFailures = 0;
    volatile LONG gOpenXREndSessionAttempts = 0;
    volatile LONG gOpenXREndSessionFailures = 0;
    volatile LONG gOpenXRFrameWaits = 0;
    volatile LONG gOpenXRFrameBegins = 0;
    volatile LONG gOpenXRFrameEnds = 0;
    volatile LONG gOpenXRFrameFailures = 0;
    volatile LONG gOpenXRFrameLogs = 0;
    volatile LONG gOpenXRFrameSubmitBusy = 0;
    volatile LONG gOpenXRProjectionSubmissionPaused = 0;
    volatile LONG gOpenXRExitSessionRequests = 0;
    volatile LONG gOpenXRExitSessionFailures = 0;
    volatile LONG gF10SoftStopRequests = 0;
    volatile LONG gOpenXRViewLocateAttempts = 0;
    volatile LONG gOpenXRViewLocateSuccesses = 0;
    volatile LONG gOpenXRViewLocateFailures = 0;
    volatile LONG gOpenXRProjectionLayerAttempts = 0;
    volatile LONG gOpenXRProjectionLayerSuccesses = 0;
    volatile LONG gOpenXRProjectionLayerFailures = 0;
    volatile LONG gOpenXRGameFrameCopyAttempts = 0;
    volatile LONG gOpenXRGameFrameCopySuccesses = 0;
    volatile LONG gOpenXRGameFrameCopyFailures = 0;
    volatile LONG gOpenXRGameFrameBlitAttempts = 0;
    volatile LONG gOpenXRGameFrameBlitSuccesses = 0;
    volatile LONG gOpenXRGameFrameBlitFailures = 0;
    volatile LONG gOpenXRGameFrameBlitFallbacks = 0;
    volatile LONG gOpenXRSwapchainFormatEnumerations = 0;
    volatile LONG gOpenXRSwapchainFormatFailures = 0;
    volatile LONG gOpenXRSwapchainCreateAttempts = 0;
    volatile LONG gOpenXRSwapchainCreateFailures = 0;
    volatile LONG gOpenXRSwapchainImageEnumerations = 0;
    volatile LONG gOpenXRSwapchainImageFailures = 0;
    volatile LONG gOpenXRSwapchainAcquireReleaseProbeAttempts = 0;
    volatile LONG gOpenXRSwapchainAcquireReleaseProbeSuccesses = 0;
    volatile LONG gOpenXRSwapchainAcquireReleaseProbeFailures = 0;
    volatile LONG gOpenXRSwapchainAcquireReleaseProbeTimeouts = 0;
    volatile LONG gOpenXRSwapchainImageWriteProbeAttempts = 0;
    volatile LONG gOpenXRSwapchainImageWriteProbeSuccesses = 0;
    volatile LONG gOpenXRSwapchainImageWriteProbeFailures = 0;
    volatile LONG gOpenXRSwapchainImageReadbackProbeAttempts = 0;
    volatile LONG gOpenXRSwapchainImageReadbackProbeSuccesses = 0;
    volatile LONG gOpenXRSwapchainImageReadbackProbeFailures = 0;
    volatile LONG gOpenXRTransientBeginEndHandshakeAttempts = 0;
    volatile LONG gOpenXRTransientBeginEndHandshakeSuccesses = 0;
    volatile LONG gOpenXRTransientBeginEndHandshakeFailures = 0;
    volatile LONG gOpenXRDiagnosticSessionProbeCompleted = 0;
    volatile LONG gOpenXRDiagnosticSessionTeardowns = 0;
    volatile LONG gOpenXRBridgeCreateBusy = 0;
    volatile LONG gOpenXRBridgeCreateAttempts = 0;
    volatile LONG gOpenXRBridgeCreateFailures = 0;
    volatile LONG gOpenXRBridgeClearCalls = 0;
    volatile LONG gOpenXRBridgeClearFailures = 0;
    volatile LONG gOpenXRBridgeClearLogs = 0;
    volatile LONG gOpenXRBridgeReadbackAttempts = 0;
    volatile LONG gOpenXRBridgeReadbackSuccesses = 0;
    volatile LONG gOpenXRBridgeReadbackFailures = 0;
    volatile LONG gOpenXRBridgeReadbackLogs = 0;

    SceneListCoordinatorFn gOriginalSceneListCoordinator = nullptr;
    PresentFn gOriginalPresent = nullptr;

    using D3DCompileFn = HRESULT(WINAPI*)(
        LPCVOID,
        SIZE_T,
        LPCSTR,
        const D3D_SHADER_MACRO*,
        ID3DInclude*,
        LPCSTR,
        LPCSTR,
        UINT,
        UINT,
        ID3DBlob**,
        ID3DBlob**);

    HMODULE gD3DCompilerModule = nullptr;
    D3DCompileFn gD3DCompile = nullptr;
    ID3D11Device* gOpenXRBlitDevice = nullptr;
    ID3D11VertexShader* gOpenXRBlitVertexShader = nullptr;
    ID3D11PixelShader* gOpenXRBlitPixelShader = nullptr;
    ID3D11SamplerState* gOpenXRBlitSampler = nullptr;
    ID3D11RasterizerState* gOpenXRBlitRasterizer = nullptr;
    ID3D11Buffer* gOpenXRBlitConstantBuffer = nullptr;
    ID3D11Texture2D* gOpenXRBlitSourceTexture = nullptr;
    ID3D11ShaderResourceView* gOpenXRBlitSourceSRV = nullptr;
    D3D11_TEXTURE2D_DESC gOpenXRBlitSourceDesc{};
    bool gOpenXRBlitSourceDescValid = false;

    struct OpenXRBlitConstants
    {
        float uvScale[2]{ 1.0f, 1.0f };
        float uvOffset[2]{ 0.0f, 0.0f };
    };

    struct SimYawTiming
    {
        LONG phase = 0;
        DWORD elapsedMs = 0;
        DWORD activeMs = 0;
        float yawRadians = 0.0f;
        float yawDegrees = 0.0f;
        float pitchRadians = 0.0f;
        float pitchDegrees = 0.0f;
        float rollRadians = 0.0f;
        float rollDegrees = 0.0f;
        float localTranslation[3]{};
    };

    struct HeadsetPose
    {
        float yawRadians = 0.0f;
        float pitchRadians = 0.0f;
        float rollRadians = 0.0f;
        float orientationQuaternion[4]{ 0.0f, 0.0f, 0.0f, 1.0f };
        float rawOpenXRTrackingDeltaMeters[3]{};
        float localTranslation[3]{};
        bool useOrientationQuaternion = false;
        bool hasRawOpenXRTrackingDeltaMeters = false;
        bool valid = true;
    };

    struct PoseProviderSample
    {
        SimYawTiming timing{};
        HeadsetPose pose{};
        LONG sampleId = 0;
        const char* providerName = kPoseProviderName;
        const char* backendName = kPoseProviderBackendName;
        bool realPoseBackend = false;
        bool sharedMemoryConnected = false;
        bool fallbackToStub = true;
        bool valid = true;
    };

    struct Quaternion
    {
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
        float w = 1.0f;
    };

    struct CoordinatorYawMutation
    {
        int managerSlot = -1;
        void* manager = nullptr;
        void* source = nullptr;
        void* matrixAddress = nullptr;
        float native[16]{};
        float yawed[16]{};
        float cameraWorldPosition[3]{};
        bool written = false;
        bool restored = false;
        bool superseded = false;
    };

    HeadsetPose gOpenXRLatestHeadPose{};
    bool gOpenXRHeadPoseCenterValid = false;
    Quaternion gOpenXRHeadPoseCenterOrientation{};
    float gOpenXRHeadPoseCenterPosition[3]{};

    bool IsFiniteFloat(float value)
    {
        return std::isfinite(value);
    }

    float GetCameraStartLocalZOffset()
    {
        const LONG offsetMicro =
            InterlockedCompareExchange(
                &gOpenXRCameraStartLocalZOffsetMicroUnits,
                0,
                0);
        return
            static_cast<float>(offsetMicro) /
            kOpenXRCameraStartLocalZOffsetMicroScale;
    }

    float AdjustCameraStartLocalZOffset(bool farther)
    {
        const LONG current =
            InterlockedCompareExchange(
                &gOpenXRCameraStartLocalZOffsetMicroUnits,
                0,
                0);
        const LONG delta =
            farther ?
                kOpenXRCameraStartLocalZOffsetStepMicroUnits :
                -kOpenXRCameraStartLocalZOffsetStepMicroUnits;
        const LONG updated =
            InterlockedExchangeAdd(
                &gOpenXRCameraStartLocalZOffsetMicroUnits,
                delta) + delta;
        (void)current;
        return
            static_cast<float>(updated) /
            kOpenXRCameraStartLocalZOffsetMicroScale;
    }

    float GetProjectionFovScale()
    {
        const LONG scaleMicro =
            InterlockedCompareExchange(
                &gOpenXRProjectionFovScaleMicro,
                0,
                0);
        return
            static_cast<float>(scaleMicro) /
            kOpenXRProjectionFovScaleMicroScale;
    }

    float SetProjectionFovScaleMicro(LONG scaleMicro)
    {
        const LONG clamped =
            (std::max)(
                kOpenXRProjectionFovScaleMinMicro,
                (std::min)(
                    scaleMicro,
                    kOpenXRProjectionFovScaleMaxMicro));
        InterlockedExchange(
            &gOpenXRProjectionFovScaleMicro,
            clamped);
        return
            static_cast<float>(clamped) /
            kOpenXRProjectionFovScaleMicroScale;
    }

    float AdjustProjectionFovScale(bool wider)
    {
        const LONG current =
            InterlockedCompareExchange(
                &gOpenXRProjectionFovScaleMicro,
                0,
                0);
        const LONG delta =
            wider ?
                kOpenXRProjectionFovScaleStepMicro :
                -kOpenXRProjectionFovScaleStepMicro;
        return SetProjectionFovScaleMicro(current + delta);
    }

    float GetProjectionTopFovScale()
    {
        const LONG scaleMicro =
            InterlockedCompareExchange(
                &gOpenXRProjectionTopFovScaleMicro,
                0,
                0);
        return
            static_cast<float>(scaleMicro) /
            kOpenXRProjectionFovScaleMicroScale;
    }

    float GetProjectionBottomFovScale()
    {
        const LONG scaleMicro =
            InterlockedCompareExchange(
                &gOpenXRProjectionBottomFovScaleMicro,
                0,
                0);
        return
            static_cast<float>(scaleMicro) /
            kOpenXRProjectionFovScaleMicroScale;
    }

    float SetProjectionSideFovScaleMicro(volatile LONG* target, LONG scaleMicro)
    {
        const LONG clamped =
            (std::max)(
                kOpenXRProjectionVerticalFovScaleMinMicro,
                (std::min)(
                    scaleMicro,
                    kOpenXRProjectionVerticalFovScaleMaxMicro));
        InterlockedExchange(target, clamped);
        return
            static_cast<float>(clamped) /
            kOpenXRProjectionFovScaleMicroScale;
    }

    float AdjustProjectionVerticalFovScale(bool taller)
    {
        const LONG currentTop =
            InterlockedCompareExchange(
                &gOpenXRProjectionTopFovScaleMicro,
                0,
                0);
        const LONG currentBottom =
            InterlockedCompareExchange(
                &gOpenXRProjectionBottomFovScaleMicro,
                0,
                0);
        const LONG current =
            (currentTop + currentBottom) / 2;
        const LONG delta =
            taller ?
                kOpenXRProjectionVerticalFovScaleStepMicro :
                -kOpenXRProjectionVerticalFovScaleStepMicro;
        const LONG updated =
            (std::max)(
                kOpenXRProjectionVerticalFovScaleMinMicro,
                (std::min)(
                    current + delta,
                    kOpenXRProjectionVerticalFovScaleMaxMicro));
        SetProjectionSideFovScaleMicro(
            &gOpenXRProjectionTopFovScaleMicro,
            updated);
        return SetProjectionSideFovScaleMicro(
            &gOpenXRProjectionBottomFovScaleMicro,
            updated);
    }


    bool SafeReadBytes(const void* address, void* out, size_t size)
    {
        if (!address || !out || !size)
            return false;

        __try
        {
            memcpy(out, address, size);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            memset(out, 0, size);
            return false;
        }
    }

    bool TryCopyWritableBytes(void* dst, const void* src, size_t size)
    {
        if (!dst || !src || !size)
            return false;

        __try
        {
            memcpy(dst, src, size);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool IsFiniteVector(const float* values, int count)
    {
        if (!values || count <= 0)
            return false;

        for (int index = 0; index < count; ++index)
        {
            if (!IsFiniteFloat(values[index]))
                return false;
        }

        return true;
    }

    bool SameLuid(const LUID& lhs, const LUID& rhs)
    {
        return lhs.HighPart == rhs.HighPart && lhs.LowPart == rhs.LowPart;
    }

    const char* FeatureLevelName(D3D_FEATURE_LEVEL level)
    {
        switch (level)
        {
        case D3D_FEATURE_LEVEL_12_1:
            return "12_1";
        case D3D_FEATURE_LEVEL_12_0:
            return "12_0";
        case D3D_FEATURE_LEVEL_11_1:
            return "11_1";
        case D3D_FEATURE_LEVEL_11_0:
            return "11_0";
        case D3D_FEATURE_LEVEL_10_1:
            return "10_1";
        case D3D_FEATURE_LEVEL_10_0:
            return "10_0";
        case D3D_FEATURE_LEVEL_9_3:
            return "9_3";
        case D3D_FEATURE_LEVEL_9_2:
            return "9_2";
        case D3D_FEATURE_LEVEL_9_1:
            return "9_1";
        default:
            return "UNKNOWN";
        }
    }

    void WideToUtf8(const wchar_t* input, char* output, int outputBytes)
    {
        if (!output || outputBytes <= 0)
            return;

        output[0] = '\0';
        if (!input)
            return;

        const int written =
            WideCharToMultiByte(
                CP_UTF8,
                0,
                input,
                -1,
                output,
                outputBytes,
                nullptr,
                nullptr);
        if (written <= 0)
            output[0] = '\0';
    }

    const char* ReferenceSpaceTypeName(XrReferenceSpaceType type)
    {
        switch (type)
        {
        case XR_REFERENCE_SPACE_TYPE_VIEW:
            return "VIEW";
        case XR_REFERENCE_SPACE_TYPE_LOCAL:
            return "LOCAL";
        case XR_REFERENCE_SPACE_TYPE_STAGE:
            return "STAGE";
        default:
            return "UNKNOWN_OR_EXTENSION";
        }
    }

    const char* SessionStateName(XrSessionState state)
    {
        switch (state)
        {
        case XR_SESSION_STATE_UNKNOWN:
            return "UNKNOWN";
        case XR_SESSION_STATE_IDLE:
            return "IDLE";
        case XR_SESSION_STATE_READY:
            return "READY";
        case XR_SESSION_STATE_SYNCHRONIZED:
            return "SYNCHRONIZED";
        case XR_SESSION_STATE_VISIBLE:
            return "VISIBLE";
        case XR_SESSION_STATE_FOCUSED:
            return "FOCUSED";
        case XR_SESSION_STATE_STOPPING:
            return "STOPPING";
        case XR_SESSION_STATE_LOSS_PENDING:
            return "LOSS_PENDING";
        case XR_SESSION_STATE_EXITING:
            return "EXITING";
        default:
            return "UNKNOWN_OR_EXTENSION";
        }
    }

    const char* EventTypeName(XrStructureType type)
    {
        switch (type)
        {
        case XR_TYPE_EVENT_DATA_EVENTS_LOST:
            return "EVENTS_LOST";
        case XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING:
            return "INSTANCE_LOSS_PENDING";
        case XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED:
            return "SESSION_STATE_CHANGED";
        case XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING:
            return "REFERENCE_SPACE_CHANGE_PENDING";
        case XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED:
            return "INTERACTION_PROFILE_CHANGED";
        default:
            return "UNKNOWN_OR_EXTENSION";
        }
    }

    const char* EnvironmentBlendModeName(XrEnvironmentBlendMode mode)
    {
        switch (mode)
        {
        case XR_ENVIRONMENT_BLEND_MODE_OPAQUE:
            return "OPAQUE";
        case XR_ENVIRONMENT_BLEND_MODE_ADDITIVE:
            return "ADDITIVE";
        case XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND:
            return "ALPHA_BLEND";
        default:
            return "UNKNOWN_OR_EXTENSION";
        }
    }

    const char* DxgiFormatName(std::int64_t format)
    {
        switch (static_cast<DXGI_FORMAT>(format))
        {
        case DXGI_FORMAT_UNKNOWN:
            return "DXGI_FORMAT_UNKNOWN";
        case DXGI_FORMAT_R32G32B32A32_FLOAT:
            return "DXGI_FORMAT_R32G32B32A32_FLOAT";
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
            return "DXGI_FORMAT_R16G16B16A16_FLOAT";
        case DXGI_FORMAT_R16G16B16A16_UNORM:
            return "DXGI_FORMAT_R16G16B16A16_UNORM";
        case DXGI_FORMAT_R10G10B10A2_UNORM:
            return "DXGI_FORMAT_R10G10B10A2_UNORM";
        case DXGI_FORMAT_R11G11B10_FLOAT:
            return "DXGI_FORMAT_R11G11B10_FLOAT";
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
            return "DXGI_FORMAT_R8G8B8A8_TYPELESS";
        case DXGI_FORMAT_R8G8B8A8_UNORM:
            return "DXGI_FORMAT_R8G8B8A8_UNORM";
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
            return "DXGI_FORMAT_R8G8B8A8_UNORM_SRGB";
        case DXGI_FORMAT_B8G8R8A8_UNORM:
            return "DXGI_FORMAT_B8G8R8A8_UNORM";
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            return "DXGI_FORMAT_B8G8R8A8_UNORM_SRGB";
        case DXGI_FORMAT_B8G8R8X8_UNORM:
            return "DXGI_FORMAT_B8G8R8X8_UNORM";
        case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
            return "DXGI_FORMAT_B8G8R8X8_UNORM_SRGB";
        case DXGI_FORMAT_D32_FLOAT:
            return "DXGI_FORMAT_D32_FLOAT";
        case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
            return "DXGI_FORMAT_D32_FLOAT_S8X24_UINT";
        case DXGI_FORMAT_D24_UNORM_S8_UINT:
            return "DXGI_FORMAT_D24_UNORM_S8_UINT";
        case DXGI_FORMAT_D16_UNORM:
            return "DXGI_FORMAT_D16_UNORM";
        default:
            return "UNKNOWN_OR_EXTENSION";
        }
    }

    bool ResolveTypedColorViewFormats(
        DXGI_FORMAT resourceFormat,
        DXGI_FORMAT requestedFormat,
        DXGI_FORMAT* primaryViewFormat,
        DXGI_FORMAT* fallbackViewFormat)
    {
        if (!primaryViewFormat || !fallbackViewFormat)
            return false;

        *primaryViewFormat = requestedFormat;
        *fallbackViewFormat = DXGI_FORMAT_UNKNOWN;

        switch (resourceFormat)
        {
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
            if (kOpenXRUseSDRUnormRTVForGameFrameBlit &&
                !gGameSwapChainHDRLikely &&
                requestedFormat == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB)
            {
                *primaryViewFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
            }
            else if (requestedFormat == DXGI_FORMAT_R8G8B8A8_UNORM ||
                requestedFormat == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB)
            {
                *primaryViewFormat = requestedFormat;
            }
            else
            {
                *primaryViewFormat = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
            }

            *fallbackViewFormat =
                *primaryViewFormat == DXGI_FORMAT_R8G8B8A8_UNORM ?
                    DXGI_FORMAT_R8G8B8A8_UNORM_SRGB :
                    DXGI_FORMAT_R8G8B8A8_UNORM;
            return true;
        default:
            return resourceFormat != DXGI_FORMAT_UNKNOWN &&
                resourceFormat != DXGI_FORMAT_R8G8B8A8_TYPELESS;
        }
    }

    const char* DxgiSwapEffectName(DXGI_SWAP_EFFECT swapEffect)
    {
        switch (swapEffect)
        {
        case DXGI_SWAP_EFFECT_DISCARD:
            return "DISCARD";
        case DXGI_SWAP_EFFECT_SEQUENTIAL:
            return "SEQUENTIAL";
        case DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL:
            return "FLIP_SEQUENTIAL";
        case DXGI_SWAP_EFFECT_FLIP_DISCARD:
            return "FLIP_DISCARD";
        default:
            return "UNKNOWN";
        }
    }

    const char* DxgiColorSpaceName(DXGI_COLOR_SPACE_TYPE colorSpace)
    {
        switch (colorSpace)
        {
        case DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709:
            return "RGB_FULL_G22_NONE_P709";
        case DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709:
            return "RGB_FULL_G10_NONE_P709";
        case DXGI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P709:
            return "RGB_STUDIO_G22_NONE_P709";
        case DXGI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P2020:
            return "RGB_STUDIO_G22_NONE_P2020";
        case DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020:
            return "RGB_FULL_G2084_NONE_P2020";
        case DXGI_COLOR_SPACE_RGB_STUDIO_G2084_NONE_P2020:
            return "RGB_STUDIO_G2084_NONE_P2020";
        case DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P2020:
            return "RGB_FULL_G22_NONE_P2020";
        default:
            return "UNKNOWN_OR_EXTENSION";
        }
    }

    bool IsHdrDxgiFormat(DXGI_FORMAT format)
    {
        return format == DXGI_FORMAT_R10G10B10A2_UNORM ||
            format == DXGI_FORMAT_R16G16B16A16_FLOAT ||
            format == DXGI_FORMAT_R11G11B10_FLOAT;
    }

    bool IsR8G8B8A8CopyFamily(DXGI_FORMAT format)
    {
        return format == DXGI_FORMAT_R8G8B8A8_TYPELESS ||
            format == DXGI_FORMAT_R8G8B8A8_UNORM ||
            format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    }

    bool IsB8G8R8A8CopyFamily(DXGI_FORMAT format)
    {
        return format == DXGI_FORMAT_B8G8R8A8_TYPELESS ||
            format == DXGI_FORMAT_B8G8R8A8_UNORM ||
            format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    }

    bool IsB8G8R8X8CopyFamily(DXGI_FORMAT format)
    {
        return format == DXGI_FORMAT_B8G8R8X8_TYPELESS ||
            format == DXGI_FORMAT_B8G8R8X8_UNORM ||
            format == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB;
    }

    bool IsDirectCopyCompatibleColorFormat(
        DXGI_FORMAT sourceFormat,
        DXGI_FORMAT destinationFormat)
    {
        if (sourceFormat == destinationFormat)
            return true;

        return
            (IsR8G8B8A8CopyFamily(sourceFormat) &&
                IsR8G8B8A8CopyFamily(destinationFormat)) ||
            (IsB8G8R8A8CopyFamily(sourceFormat) &&
                IsB8G8R8A8CopyFamily(destinationFormat)) ||
            (IsB8G8R8X8CopyFamily(sourceFormat) &&
                IsB8G8R8X8CopyFamily(destinationFormat));
    }

    struct D3D11PipelineStateBackup
    {
        ID3D11InputLayout* inputLayout = nullptr;
        D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
        ID3D11VertexShader* vertexShader = nullptr;
        ID3D11PixelShader* pixelShader = nullptr;
        ID3D11ShaderResourceView* pixelShaderResource = nullptr;
        ID3D11SamplerState* pixelSampler = nullptr;
        ID3D11Buffer* pixelConstantBuffer = nullptr;
        ID3D11RasterizerState* rasterizerState = nullptr;
        UINT viewportCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
        D3D11_VIEWPORT viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
        ID3D11RenderTargetView* renderTargets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
        ID3D11DepthStencilView* depthStencilView = nullptr;
        ID3D11BlendState* blendState = nullptr;
        FLOAT blendFactor[4]{};
        UINT sampleMask = 0xFFFFFFFFu;
        ID3D11DepthStencilState* depthStencilState = nullptr;
        UINT stencilRef = 0;
    };

    void SaveD3D11PipelineState(
        ID3D11DeviceContext* context,
        D3D11PipelineStateBackup& state)
    {
        if (!context)
            return;

        context->IAGetInputLayout(&state.inputLayout);
        context->IAGetPrimitiveTopology(&state.topology);
        context->VSGetShader(&state.vertexShader, nullptr, nullptr);
        context->PSGetShader(&state.pixelShader, nullptr, nullptr);
        context->PSGetShaderResources(0, 1, &state.pixelShaderResource);
        context->PSGetSamplers(0, 1, &state.pixelSampler);
        context->PSGetConstantBuffers(0, 1, &state.pixelConstantBuffer);
        context->RSGetState(&state.rasterizerState);
        context->RSGetViewports(&state.viewportCount, state.viewports);
        context->OMGetRenderTargets(
            D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT,
            state.renderTargets,
            &state.depthStencilView);
        context->OMGetBlendState(
            &state.blendState,
            state.blendFactor,
            &state.sampleMask);
        context->OMGetDepthStencilState(
            &state.depthStencilState,
            &state.stencilRef);
    }

    void RestoreD3D11PipelineState(
        ID3D11DeviceContext* context,
        D3D11PipelineStateBackup& state)
    {
        if (!context)
            return;

        context->IASetInputLayout(state.inputLayout);
        context->IASetPrimitiveTopology(state.topology);
        context->VSSetShader(state.vertexShader, nullptr, 0);
        context->PSSetShader(state.pixelShader, nullptr, 0);
        context->PSSetShaderResources(0, 1, &state.pixelShaderResource);
        context->PSSetSamplers(0, 1, &state.pixelSampler);
        context->PSSetConstantBuffers(0, 1, &state.pixelConstantBuffer);
        context->RSSetState(state.rasterizerState);
        context->RSSetViewports(state.viewportCount, state.viewports);
        context->OMSetRenderTargets(
            D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT,
            state.renderTargets,
            state.depthStencilView);
        context->OMSetBlendState(
            state.blendState,
            state.blendFactor,
            state.sampleMask);
        context->OMSetDepthStencilState(
            state.depthStencilState,
            state.stencilRef);

        if (state.inputLayout)
            state.inputLayout->Release();
        if (state.vertexShader)
            state.vertexShader->Release();
        if (state.pixelShader)
            state.pixelShader->Release();
        if (state.pixelShaderResource)
            state.pixelShaderResource->Release();
        if (state.pixelSampler)
            state.pixelSampler->Release();
        if (state.pixelConstantBuffer)
            state.pixelConstantBuffer->Release();
        if (state.rasterizerState)
            state.rasterizerState->Release();
        for (ID3D11RenderTargetView*& renderTarget : state.renderTargets)
        {
            if (renderTarget)
                renderTarget->Release();
            renderTarget = nullptr;
        }
        if (state.depthStencilView)
            state.depthStencilView->Release();
        if (state.blendState)
            state.blendState->Release();
        if (state.depthStencilState)
            state.depthStencilState->Release();
    }

    void ReleaseOpenXRGameFrameBlitResources()
    {
        if (gOpenXRBlitSourceSRV)
        {
            gOpenXRBlitSourceSRV->Release();
            gOpenXRBlitSourceSRV = nullptr;
        }
        if (gOpenXRBlitSourceTexture)
        {
            gOpenXRBlitSourceTexture->Release();
            gOpenXRBlitSourceTexture = nullptr;
        }
        gOpenXRBlitSourceDesc = {};
        gOpenXRBlitSourceDescValid = false;

        if (gOpenXRBlitRasterizer)
        {
            gOpenXRBlitRasterizer->Release();
            gOpenXRBlitRasterizer = nullptr;
        }
        if (gOpenXRBlitConstantBuffer)
        {
            gOpenXRBlitConstantBuffer->Release();
            gOpenXRBlitConstantBuffer = nullptr;
        }
        if (gOpenXRBlitSampler)
        {
            gOpenXRBlitSampler->Release();
            gOpenXRBlitSampler = nullptr;
        }
        if (gOpenXRBlitPixelShader)
        {
            gOpenXRBlitPixelShader->Release();
            gOpenXRBlitPixelShader = nullptr;
        }
        if (gOpenXRBlitVertexShader)
        {
            gOpenXRBlitVertexShader->Release();
            gOpenXRBlitVertexShader = nullptr;
        }
        if (gOpenXRBlitDevice)
        {
            gOpenXRBlitDevice->Release();
            gOpenXRBlitDevice = nullptr;
        }
        if (gD3DCompilerModule)
        {
            FreeLibrary(gD3DCompilerModule);
            gD3DCompilerModule = nullptr;
            gD3DCompile = nullptr;
        }
    }

    bool EnsureD3DCompilerLoaded()
    {
        if (gD3DCompile)
            return true;

        const char* compilerNames[]{
            "d3dcompiler_47.dll",
            "d3dcompiler_46.dll",
            "d3dcompiler_43.dll"
        };
        for (const char* name : compilerNames)
        {
            gD3DCompilerModule = LoadLibraryA(name);
            if (!gD3DCompilerModule)
                continue;

            gD3DCompile =
                reinterpret_cast<D3DCompileFn>(
                    GetProcAddress(gD3DCompilerModule, "D3DCompile"));
            if (gD3DCompile)
            {
                KAI_Log("[OPENXR-GAME-FRAME-BLIT] D3DCompiler=LOADED Module=%s Handle=%p DynamicLoad=YES LinkDependency=NO",
                    name,
                    gD3DCompilerModule);
                return true;
            }

            FreeLibrary(gD3DCompilerModule);
            gD3DCompilerModule = nullptr;
        }

        KAI_Log("[OPENXR-GAME-FRAME-BLIT] D3DCompiler=FAILED DynamicLoad=YES LinkDependency=NO Fallback=CENTER_UNSCALED_COPY");
        return false;
    }

    bool IsHdrColorSpace(DXGI_COLOR_SPACE_TYPE colorSpace)
    {
        return colorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 ||
            colorSpace == DXGI_COLOR_SPACE_RGB_STUDIO_G2084_NONE_P2020 ||
            colorSpace == DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P2020 ||
            colorSpace == DXGI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P2020;
    }

    bool IsDepthDxgiFormat(std::int64_t format)
    {
        const DXGI_FORMAT dxgiFormat = static_cast<DXGI_FORMAT>(format);
        return dxgiFormat == DXGI_FORMAT_D32_FLOAT ||
            dxgiFormat == DXGI_FORMAT_D32_FLOAT_S8X24_UINT ||
            dxgiFormat == DXGI_FORMAT_D24_UNORM_S8_UINT ||
            dxgiFormat == DXGI_FORMAT_D16_UNORM;
    }

    int PreferredColorSwapchainFormatRank(std::int64_t format)
    {
        if (IsDepthDxgiFormat(format))
            return 1000;

        switch (static_cast<DXGI_FORMAT>(format))
        {
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
            return gGameSwapChainHDRLikely ? 0 : 5;
        case DXGI_FORMAT_R10G10B10A2_UNORM:
            return gGameSwapChainHDRLikely ? 1 : 4;
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
            return gGameSwapChainHDRLikely ? 2 : 0;
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            return gGameSwapChainHDRLikely ? 3 : 1;
        case DXGI_FORMAT_R8G8B8A8_UNORM:
            return gGameSwapChainHDRLikely ? 4 : 2;
        case DXGI_FORMAT_B8G8R8A8_UNORM:
            return gGameSwapChainHDRLikely ? 5 : 3;
        default:
            return 1000;
        }
    }

    bool IsOpenXRSessionBegun()
    {
        return InterlockedCompareExchange(&gOpenXRSessionBegun, 0, 0) != 0;
    }

    void TryBeginOpenXRSessionOnReady()
    {
        if (gOpenXRSession == XR_NULL_HANDLE ||
            gOpenXRSessionState != XR_SESSION_STATE_READY ||
            IsOpenXRSessionBegun())
        {
            return;
        }

        if (!kOpenXRBeginSessionEnabled)
        {
            const LONG deferralIndex =
                InterlockedIncrement(&gOpenXRBeginSessionDeferrals);
            if (deferralIndex <= 4)
            {
                KAI_Log("[OPENXR-BEGIN-SESSION] Deferred=YES DeferralIndex=%ld Reason=WAIT_FOR_LAYER_SUBMISSION_POLICY Session=%p SessionState=%d(%s) ViewConfiguration=PRIMARY_STEREO xrBeginSessionCalled=NO FrameWait=NO PoseLocate=NO SwapchainsReady=%s Layers=0 CameraPoseSource=OPENXR_LOCATED_VIEW_CENTER_POSE_THEN_SHARED_MEMORY_THEN_STUB HeadsetTakeoverAvoided=YES HeadsetAgnostic=YES",
                    static_cast<long>(deferralIndex),
                    gOpenXRSession,
                    static_cast<int>(gOpenXRSessionState),
                    SessionStateName(gOpenXRSessionState),
                    gOpenXRColorSwapchainsReady ? "YES" : "NO");
            }
            return;
        }

        if (InterlockedCompareExchange(&gOpenXRBeginSessionAttempts, 1, 0) != 0)
            return;

        XrSessionBeginInfo beginInfo{ XR_TYPE_SESSION_BEGIN_INFO };
        beginInfo.primaryViewConfigurationType =
            XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;

        const XrResult result = xrBeginSession(gOpenXRSession, &beginInfo);
        const bool success = XR_SUCCEEDED(result);
        if (success)
            InterlockedExchange(&gOpenXRSessionBegun, 1);
        else
            InterlockedIncrement(&gOpenXRBeginSessionFailures);

        KAI_Log("[OPENXR-BEGIN-SESSION] Result=%d Success=%s Session=%p SessionState=%d(%s) ViewConfiguration=PRIMARY_STEREO FrameLoop=ENABLED_BY_POLICY PoseLocate=NO SwapchainsReady=%s CameraPoseSource=OPENXR_LOCATED_VIEW_CENTER_POSE_THEN_SHARED_MEMORY_THEN_STUB HeadsetAgnostic=YES",
            static_cast<int>(result),
            success ? "YES" : "NO",
            gOpenXRSession,
            static_cast<int>(gOpenXRSessionState),
            SessionStateName(gOpenXRSessionState),
            gOpenXRColorSwapchainsReady ? "YES" : "NO");
    }

    void EndOpenXRSessionIfBegun(const char* reason)
    {
        if (gOpenXRSession == XR_NULL_HANDLE)
            return;

        if (!IsOpenXRSessionBegun())
            return;

        if (gOpenXRSessionState != XR_SESSION_STATE_STOPPING)
        {
            KAI_Log("[OPENXR-END-SESSION] Skipped=YES Reason=%s Session=%p LastSessionState=%d(%s) Policy=ONLY_CALL_XRENDSESSION_WHEN_RUNTIME_REPORTS_STOPPING AvoidsExpectedError=XR_ERROR_SESSION_NOT_STOPPING FrameWaits=%ld FrameBegins=%ld FrameEnds=%ld PoseLocate=NO CameraPoseSource=OPENXR_LOCATED_VIEW_CENTER_POSE_THEN_SHARED_MEMORY_THEN_STUB HeadsetAgnostic=YES",
                reason ? reason : "UNKNOWN",
                gOpenXRSession,
                static_cast<int>(gOpenXRSessionState),
                SessionStateName(gOpenXRSessionState),
                static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameWaits, 0, 0)),
                static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameBegins, 0, 0)),
                static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameEnds, 0, 0)));
            return;
        }

        if (InterlockedCompareExchange(&gOpenXRSessionBegun, 0, 1) != 1)
            return;

        InterlockedIncrement(&gOpenXREndSessionAttempts);
        const XrResult result = xrEndSession(gOpenXRSession);
        const bool success = XR_SUCCEEDED(result);
        if (!success)
        {
            InterlockedExchange(&gOpenXRSessionBegun, 1);
            InterlockedIncrement(&gOpenXREndSessionFailures);
        }

        KAI_Log("[OPENXR-END-SESSION] Result=%d Success=%s Reason=%s Session=%p LastSessionState=%d(%s) FrameWaits=%ld FrameBegins=%ld FrameEnds=%ld PoseLocate=NO CameraPoseSource=OPENXR_LOCATED_VIEW_CENTER_POSE_THEN_SHARED_MEMORY_THEN_STUB HeadsetAgnostic=YES",
            static_cast<int>(result),
            success ? "YES" : "NO",
            reason ? reason : "UNKNOWN",
            gOpenXRSession,
            static_cast<int>(gOpenXRSessionState),
            SessionStateName(gOpenXRSessionState),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameWaits, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameBegins, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameEnds, 0, 0)));
    }

    void RequestOpenXRSessionExitIfBegun(const char* reason)
    {
        if (gOpenXRSession == XR_NULL_HANDLE || !IsOpenXRSessionBegun())
            return;

        InterlockedIncrement(&gOpenXRExitSessionRequests);
        const XrResult result = xrRequestExitSession(gOpenXRSession);
        const bool success = XR_SUCCEEDED(result);
        if (!success)
            InterlockedIncrement(&gOpenXRExitSessionFailures);

        KAI_Log("[OPENXR-REQUEST-EXIT-SESSION] Result=%d Success=%s Reason=%s Session=%p LastSessionState=%d(%s) FrameWaits=%ld FrameBegins=%ld FrameEnds=%ld ProjectionSubmissionPaused=%s DestroySessionNow=NO WaitForRuntimeSTOPPING=YES HeadsetAgnostic=YES",
            static_cast<int>(result),
            success ? "YES" : "NO",
            reason ? reason : "UNKNOWN",
            gOpenXRSession,
            static_cast<int>(gOpenXRSessionState),
            SessionStateName(gOpenXRSessionState),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameWaits, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameBegins, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameEnds, 0, 0)),
            InterlockedCompareExchange(
                &gOpenXRProjectionSubmissionPaused,
                0,
                0) != 0 ? "YES" : "NO");
    }

    struct OpenXRGameFrameCopyResult
    {
        bool attempted = false;
        bool copied = false;
        bool usedShaderBlit = false;
        bool scaled = false;
        bool sameDevice = false;
        const char* reason = "NOT_ATTEMPTED";
        const char* copyMode = "NOT_ATTEMPTED";
        HRESULT getBufferResult = E_FAIL;
        HRESULT shaderSetupResult = E_FAIL;
        HRESULT sourceTextureResult = E_FAIL;
        HRESULT sourceSRVResult = E_FAIL;
        DXGI_FORMAT sourceFormat = DXGI_FORMAT_UNKNOWN;
        DXGI_FORMAT destinationFormat = DXGI_FORMAT_UNKNOWN;
        UINT sourceWidth = 0;
        UINT sourceHeight = 0;
        UINT sourceSamples = 0;
        UINT destinationWidth = 0;
        UINT destinationHeight = 0;
        UINT destinationSamples = 0;
        UINT copyWidth = 0;
        UINT copyHeight = 0;
        UINT destinationX = 0;
        UINT destinationY = 0;
        float headsetViewZoom = 1.0f;
        float uvScaleX = 1.0f;
        float uvScaleY = 1.0f;
        float uvOffsetX = 0.0f;
        float uvOffsetY = 0.0f;
    };

    bool EnsureOpenXRGameFrameBlitResources(
        ID3D11Device* device,
        const D3D11_TEXTURE2D_DESC& sourceDesc,
        OpenXRGameFrameCopyResult& result)
    {
        if (!device)
        {
            result.shaderSetupResult = E_POINTER;
            return false;
        }

        if (gOpenXRBlitDevice && gOpenXRBlitDevice != device)
            ReleaseOpenXRGameFrameBlitResources();

        if (!gOpenXRBlitDevice)
        {
            device->AddRef();
            gOpenXRBlitDevice = device;
        }

        if (!gOpenXRBlitVertexShader || !gOpenXRBlitPixelShader)
        {
            if (!EnsureD3DCompilerLoaded())
            {
                result.shaderSetupResult = HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
                return false;
            }

            static const char* shaderSource =
                "Texture2D SourceTexture : register(t0);\n"
                "SamplerState LinearClampSampler : register(s0);\n"
                "cbuffer BlitConstants : register(b0) { float2 UvScale; float2 UvOffset; };\n"
                "struct VSOut { float4 Position : SV_Position; float2 TexCoord : TEXCOORD0; };\n"
                "VSOut VSMain(uint vertexId : SV_VertexID)\n"
                "{\n"
                "    float2 positions[3] = { float2(-1.0, -1.0), float2(-1.0, 3.0), float2(3.0, -1.0) };\n"
                "    float2 texcoords[3] = { float2(0.0, 1.0), float2(0.0, -1.0), float2(2.0, 1.0) };\n"
                "    VSOut output;\n"
                "    output.Position = float4(positions[vertexId], 0.0, 1.0);\n"
                "    output.TexCoord = texcoords[vertexId];\n"
                "    return output;\n"
                "}\n"
                "float4 PSMain(VSOut input) : SV_Target\n"
                "{\n"
                "    float2 uv = input.TexCoord * UvScale + UvOffset;\n"
                "    return SourceTexture.Sample(LinearClampSampler, uv);\n"
                "}\n";

            ID3DBlob* vertexShaderBlob = nullptr;
            ID3DBlob* pixelShaderBlob = nullptr;
            ID3DBlob* errorBlob = nullptr;
            HRESULT compileVS =
                gD3DCompile(
                    shaderSource,
                    strlen(shaderSource),
                    "P5R_VR_OpenXR_GameFrameBlit",
                    nullptr,
                    nullptr,
                    "VSMain",
                    "vs_4_0",
                    D3DCOMPILE_ENABLE_STRICTNESS,
                    0,
                    &vertexShaderBlob,
                    &errorBlob);
            if (errorBlob)
                errorBlob->Release();
            errorBlob = nullptr;

            HRESULT compilePS = E_FAIL;
            if (SUCCEEDED(compileVS))
            {
                compilePS =
                    gD3DCompile(
                        shaderSource,
                        strlen(shaderSource),
                        "P5R_VR_OpenXR_GameFrameBlit",
                        nullptr,
                        nullptr,
                        "PSMain",
                        "ps_4_0",
                        D3DCOMPILE_ENABLE_STRICTNESS,
                        0,
                        &pixelShaderBlob,
                        &errorBlob);
                if (errorBlob)
                    errorBlob->Release();
            }

            HRESULT createVS = E_FAIL;
            HRESULT createPS = E_FAIL;
            if (SUCCEEDED(compileVS) && vertexShaderBlob)
            {
                createVS =
                    device->CreateVertexShader(
                        vertexShaderBlob->GetBufferPointer(),
                        vertexShaderBlob->GetBufferSize(),
                        nullptr,
                        &gOpenXRBlitVertexShader);
            }
            if (SUCCEEDED(compilePS) && pixelShaderBlob)
            {
                createPS =
                    device->CreatePixelShader(
                        pixelShaderBlob->GetBufferPointer(),
                        pixelShaderBlob->GetBufferSize(),
                        nullptr,
                        &gOpenXRBlitPixelShader);
            }

            if (vertexShaderBlob)
                vertexShaderBlob->Release();
            if (pixelShaderBlob)
                pixelShaderBlob->Release();

            result.shaderSetupResult =
                FAILED(compileVS) ? compileVS :
                FAILED(compilePS) ? compilePS :
                FAILED(createVS) ? createVS :
                createPS;
            if (FAILED(result.shaderSetupResult))
                return false;
        }

        if (!gOpenXRBlitSampler)
        {
            D3D11_SAMPLER_DESC samplerDesc{};
            samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
            samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
            samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
            result.shaderSetupResult =
                device->CreateSamplerState(
                    &samplerDesc,
                    &gOpenXRBlitSampler);
            if (FAILED(result.shaderSetupResult))
                return false;
        }

        if (!gOpenXRBlitRasterizer)
        {
            D3D11_RASTERIZER_DESC rasterizerDesc{};
            rasterizerDesc.FillMode = D3D11_FILL_SOLID;
            rasterizerDesc.CullMode = D3D11_CULL_NONE;
            rasterizerDesc.DepthClipEnable = TRUE;
            result.shaderSetupResult =
                device->CreateRasterizerState(
                    &rasterizerDesc,
                    &gOpenXRBlitRasterizer);
            if (FAILED(result.shaderSetupResult))
                return false;
        }

        if (!gOpenXRBlitConstantBuffer)
        {
            D3D11_BUFFER_DESC bufferDesc{};
            bufferDesc.ByteWidth = sizeof(OpenXRBlitConstants);
            bufferDesc.Usage = D3D11_USAGE_DYNAMIC;
            bufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            bufferDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            result.shaderSetupResult =
                device->CreateBuffer(
                    &bufferDesc,
                    nullptr,
                    &gOpenXRBlitConstantBuffer);
            if (FAILED(result.shaderSetupResult))
                return false;
        }

        const bool sourceTextureMatches =
            gOpenXRBlitSourceDescValid &&
            gOpenXRBlitSourceDesc.Width == sourceDesc.Width &&
            gOpenXRBlitSourceDesc.Height == sourceDesc.Height &&
            gOpenXRBlitSourceDesc.Format == sourceDesc.Format &&
            gOpenXRBlitSourceDesc.SampleDesc.Count ==
                sourceDesc.SampleDesc.Count;

        if (!sourceTextureMatches)
        {
            if (gOpenXRBlitSourceSRV)
            {
                gOpenXRBlitSourceSRV->Release();
                gOpenXRBlitSourceSRV = nullptr;
            }
            if (gOpenXRBlitSourceTexture)
            {
                gOpenXRBlitSourceTexture->Release();
                gOpenXRBlitSourceTexture = nullptr;
            }
            gOpenXRBlitSourceDescValid = false;

            D3D11_TEXTURE2D_DESC blitSourceDesc{};
            blitSourceDesc.Width = sourceDesc.Width;
            blitSourceDesc.Height = sourceDesc.Height;
            blitSourceDesc.MipLevels = 1;
            blitSourceDesc.ArraySize = 1;
            blitSourceDesc.Format = sourceDesc.Format;
            blitSourceDesc.SampleDesc.Count = 1;
            blitSourceDesc.SampleDesc.Quality = 0;
            blitSourceDesc.Usage = D3D11_USAGE_DEFAULT;
            blitSourceDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

            result.sourceTextureResult =
                device->CreateTexture2D(
                    &blitSourceDesc,
                    nullptr,
                    &gOpenXRBlitSourceTexture);
            if (FAILED(result.sourceTextureResult))
                return false;

            D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
            srvDesc.Format = sourceDesc.Format;
            srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Texture2D.MipLevels = 1;
            result.sourceSRVResult =
                device->CreateShaderResourceView(
                    gOpenXRBlitSourceTexture,
                    &srvDesc,
                    &gOpenXRBlitSourceSRV);
            if (FAILED(result.sourceSRVResult))
                return false;

            gOpenXRBlitSourceDesc = blitSourceDesc;
            gOpenXRBlitSourceDescValid = true;
        }

        result.shaderSetupResult = S_OK;
        result.sourceTextureResult = result.sourceTextureResult == E_FAIL ?
            S_OK :
            result.sourceTextureResult;
        result.sourceSRVResult = result.sourceSRVResult == E_FAIL ?
            S_OK :
            result.sourceSRVResult;
        return gOpenXRBlitVertexShader &&
            gOpenXRBlitPixelShader &&
            gOpenXRBlitSampler &&
            gOpenXRBlitRasterizer &&
            gOpenXRBlitConstantBuffer &&
            gOpenXRBlitSourceTexture &&
            gOpenXRBlitSourceSRV;
    }

    bool RenderOpenXRGameFrameBlit(
        ID3D11Device* renderDevice,
        ID3D11DeviceContext* renderContext,
        ID3D11Texture2D* gameBackBuffer,
        ID3D11RenderTargetView* acquiredRTV,
        const D3D11_TEXTURE2D_DESC& sourceDesc,
        const D3D11_TEXTURE2D_DESC& destinationDesc,
        std::uint32_t eyeIndex,
        OpenXRGameFrameCopyResult& result)
    {
        (void)eyeIndex;
        if (!renderDevice || !renderContext || !gameBackBuffer || !acquiredRTV)
            return false;

        InterlockedIncrement(&gOpenXRGameFrameBlitAttempts);
        if (!EnsureOpenXRGameFrameBlitResources(renderDevice, sourceDesc, result))
        {
            InterlockedIncrement(&gOpenXRGameFrameBlitFailures);
            return false;
        }

        const float sourceAspect =
            sourceDesc.Height ?
                static_cast<float>(sourceDesc.Width) /
                    static_cast<float>(sourceDesc.Height) :
                1.0f;
        const float destinationAspect =
            destinationDesc.Height ?
                static_cast<float>(destinationDesc.Width) /
                    static_cast<float>(destinationDesc.Height) :
                1.0f;

        OpenXRBlitConstants constants{};
        constants.uvScale[0] = 1.0f;
        constants.uvScale[1] = 1.0f;
        constants.uvOffset[0] = 0.0f;
        constants.uvOffset[1] = 0.0f;
        if (kOpenXRUseAspectFillForGameFrameBlit)
        {
            if (sourceAspect > destinationAspect)
                constants.uvScale[0] = destinationAspect / sourceAspect;
            else if (sourceAspect > 0.000001f)
                constants.uvScale[1] = sourceAspect / destinationAspect;
        }
        const float safeZoom =
            kOpenXRHeadsetViewFillZoom > 0.000001f ?
                kOpenXRHeadsetViewFillZoom :
                1.0f;
        constants.uvScale[0] /= safeZoom;
        constants.uvScale[1] /= safeZoom;
        constants.uvScale[0] =
            (std::max)(0.000001f, (std::min)(constants.uvScale[0], 1.0f));
        constants.uvScale[1] =
            (std::max)(0.000001f, (std::min)(constants.uvScale[1], 1.0f));
        constants.uvOffset[0] = (1.0f - constants.uvScale[0]) * 0.5f;
        constants.uvOffset[1] = (1.0f - constants.uvScale[1]) * 0.5f;
        result.headsetViewZoom = safeZoom;
        result.uvScaleX = constants.uvScale[0];
        result.uvScaleY = constants.uvScale[1];
        result.uvOffsetX = constants.uvOffset[0];
        result.uvOffsetY = constants.uvOffset[1];

        const float viewportX = 0.0f;
        const float viewportY = 0.0f;
        const float viewportWidth = static_cast<float>(destinationDesc.Width);
        const float viewportHeight = static_cast<float>(destinationDesc.Height);

        result.destinationX =
            static_cast<UINT>(viewportX);
        result.destinationY =
            static_cast<UINT>(viewportY);
        result.copyWidth =
            static_cast<UINT>(std::max(1.0f, viewportWidth));
        result.copyHeight =
            static_cast<UINT>(std::max(1.0f, viewportHeight));

        D3D11PipelineStateBackup state{};
        SaveD3D11PipelineState(renderContext, state);

        bool drawOk = false;
        __try
        {
            renderContext->CopyResource(
                gOpenXRBlitSourceTexture,
                gameBackBuffer);

            D3D11_MAPPED_SUBRESOURCE mappedConstants{};
            const HRESULT mapResult =
                renderContext->Map(
                    gOpenXRBlitConstantBuffer,
                    0,
                    D3D11_MAP_WRITE_DISCARD,
                    0,
                    &mappedConstants);
            if (SUCCEEDED(mapResult) && mappedConstants.pData)
            {
                memcpy(
                    mappedConstants.pData,
                    &constants,
                    sizeof(constants));
                renderContext->Unmap(gOpenXRBlitConstantBuffer, 0);

                D3D11_VIEWPORT viewport{};
                viewport.TopLeftX = viewportX;
                viewport.TopLeftY = viewportY;
                viewport.Width = viewportWidth;
                viewport.Height = viewportHeight;
                viewport.MinDepth = 0.0f;
                viewport.MaxDepth = 1.0f;

                renderContext->OMSetRenderTargets(1, &acquiredRTV, nullptr);
                renderContext->RSSetViewports(1, &viewport);
                renderContext->RSSetState(gOpenXRBlitRasterizer);
                renderContext->IASetInputLayout(nullptr);
                renderContext->IASetPrimitiveTopology(
                    D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                renderContext->VSSetShader(
                    gOpenXRBlitVertexShader,
                    nullptr,
                    0);
                renderContext->PSSetShader(
                    gOpenXRBlitPixelShader,
                    nullptr,
                    0);
                renderContext->PSSetShaderResources(
                    0,
                    1,
                    &gOpenXRBlitSourceSRV);
                renderContext->PSSetSamplers(
                    0,
                    1,
                    &gOpenXRBlitSampler);
                renderContext->PSSetConstantBuffers(
                    0,
                    1,
                    &gOpenXRBlitConstantBuffer);
                renderContext->Draw(3, 0);
                drawOk = true;
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            drawOk = false;
        }

        RestoreD3D11PipelineState(renderContext, state);

        if (drawOk)
        {
            result.copied = true;
            result.usedShaderBlit = true;
            result.scaled = true;
            result.reason =
                kOpenXRUseAspectFillForGameFrameBlit ?
                    "COPIED_ASPECT_FILL_CROP_SHADER_BLIT" :
                    "COPIED_FULL_SOURCE_NO_UV_CROP_SHADER_BLIT";
            result.copyMode =
                kOpenXRUseAspectFillForGameFrameBlit ?
                    "ASPECT_FILL_CROP_SHADER_BLIT" :
                    "FULL_SOURCE_NO_UV_CROP_SHADER_BLIT";
            InterlockedIncrement(&gOpenXRGameFrameBlitSuccesses);
            return true;
        }

        InterlockedIncrement(&gOpenXRGameFrameBlitFailures);
        return false;
    }

    void BuildMonoscopicProjectionPoseAndFov(
        const XrView* locatedViews,
        XrPosef& pose,
        XrFovf& fov)
    {
        pose = locatedViews[0].pose;
        pose.position.x =
            (locatedViews[0].pose.position.x +
                locatedViews[1].pose.position.x) * 0.5f;
        pose.position.y =
            (locatedViews[0].pose.position.y +
                locatedViews[1].pose.position.y) * 0.5f;
        pose.position.z =
            (locatedViews[0].pose.position.z +
                locatedViews[1].pose.position.z) * 0.5f;

        float horizontalExtent = -locatedViews[0].fov.angleLeft;
        horizontalExtent =
            std::max(horizontalExtent, locatedViews[0].fov.angleRight);
        horizontalExtent =
            std::max(horizontalExtent, -locatedViews[1].fov.angleLeft);
        horizontalExtent =
            std::max(horizontalExtent, locatedViews[1].fov.angleRight);

        float verticalExtent = locatedViews[0].fov.angleUp;
        verticalExtent =
            std::max(verticalExtent, -locatedViews[0].fov.angleDown);
        verticalExtent =
            std::max(verticalExtent, locatedViews[1].fov.angleUp);
        verticalExtent =
            std::max(verticalExtent, -locatedViews[1].fov.angleDown);

        fov.angleLeft = -horizontalExtent;
        fov.angleRight = horizontalExtent;
        fov.angleUp = verticalExtent;
        fov.angleDown = -verticalExtent;
    }

    float ScaleProjectionFovAngle(float angle, float scale)
    {
        if (!IsFiniteFloat(angle) || !IsFiniteFloat(scale) ||
            scale <= 0.000001f)
        {
            return angle;
        }

        const float tangent = tanf(angle);
        if (!IsFiniteFloat(tangent))
            return angle;

        const float scaled = atanf(tangent * scale);
        return IsFiniteFloat(scaled) ? scaled : angle;
    }

    XrFovf ScaleProjectionFov(
        const XrFovf& fov,
        float horizontalScale,
        float topScale,
        float bottomScale)
    {
        XrFovf out = fov;
        out.angleLeft =
            ScaleProjectionFovAngle(fov.angleLeft, horizontalScale);
        out.angleRight =
            ScaleProjectionFovAngle(fov.angleRight, horizontalScale);
        out.angleUp =
            ScaleProjectionFovAngle(fov.angleUp, topScale);
        out.angleDown =
            ScaleProjectionFovAngle(fov.angleDown, bottomScale);
        return out;
    }

    bool NormalizeOpenXRQuaternion(Quaternion& q)
    {
        const float lengthSquared =
            q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
        if (!IsFiniteFloat(lengthSquared) || lengthSquared < 0.000001f)
            return false;

        const float inverseLength = 1.0f / sqrtf(lengthSquared);
        q.x *= inverseLength;
        q.y *= inverseLength;
        q.z *= inverseLength;
        q.w *= inverseLength;
        return
            IsFiniteFloat(q.x) &&
            IsFiniteFloat(q.y) &&
            IsFiniteFloat(q.z) &&
            IsFiniteFloat(q.w);
    }

    Quaternion ConjugateOpenXRQuaternion(const Quaternion& q)
    {
        Quaternion out{};
        out.x = -q.x;
        out.y = -q.y;
        out.z = -q.z;
        out.w = q.w;
        return out;
    }

    Quaternion MultiplyOpenXRQuaternions(
        const Quaternion& a,
        const Quaternion& b)
    {
        Quaternion q{};
        q.x = a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y;
        q.y = a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x;
        q.z = a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w;
        q.w = a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z;
        return q;
    }

    bool RotateVectorByOpenXRQuaternion(
        const Quaternion& rotation,
        const float in[3],
        float out[3])
    {
        if (!in || !out || !IsFiniteVector(in, 3))
            return false;

        Quaternion q = rotation;
        if (!NormalizeOpenXRQuaternion(q))
            return false;

        const Quaternion vector{ in[0], in[1], in[2], 0.0f };
        const Quaternion rotated =
            MultiplyOpenXRQuaternions(
                MultiplyOpenXRQuaternions(q, vector),
                ConjugateOpenXRQuaternion(q));

        out[0] = rotated.x;
        out[1] = rotated.y;
        out[2] = rotated.z;
        return IsFiniteVector(out, 3);
    }

    bool BuildYawAwareScaledTrackingTranslation(
        const Quaternion& relativeOrientation,
        const float recenteredWorldDelta[3],
        float scaledTrackingTranslation[3])
    {
        if (!recenteredWorldDelta ||
            !scaledTrackingTranslation ||
            !IsFiniteVector(recenteredWorldDelta, 3))
        {
            return false;
        }

        float trackingRight[3]{};
        float trackingDepth[3]{};
        const float localRight[3]{ 1.0f, 0.0f, 0.0f };
        const float localDepth[3]{ 0.0f, 0.0f, 1.0f };
        if (!RotateVectorByOpenXRQuaternion(
                relativeOrientation,
                localRight,
                trackingRight) ||
            !RotateVectorByOpenXRQuaternion(
                relativeOrientation,
                localDepth,
                trackingDepth))
        {
            return false;
        }

        trackingRight[1] = 0.0f;
        trackingDepth[1] = 0.0f;
        const float rightLength =
            sqrtf(
                trackingRight[0] * trackingRight[0] +
                trackingRight[2] * trackingRight[2]);
        const float depthLength =
            sqrtf(
                trackingDepth[0] * trackingDepth[0] +
                trackingDepth[2] * trackingDepth[2]);
        if (!IsFiniteFloat(rightLength) ||
            !IsFiniteFloat(depthLength) ||
            rightLength < 0.000001f ||
            depthLength < 0.000001f)
        {
            scaledTrackingTranslation[0] =
                recenteredWorldDelta[0] * kOpenXRHeadTranslationWorldScale;
            scaledTrackingTranslation[1] =
                recenteredWorldDelta[1] * kOpenXRHeadTranslationWorldScale;
            scaledTrackingTranslation[2] =
                recenteredWorldDelta[2] * kOpenXRHeadDepthTranslationWorldScale;
            return IsFiniteVector(scaledTrackingTranslation, 3);
        }

        trackingRight[0] /= rightLength;
        trackingRight[2] /= rightLength;
        trackingDepth[0] /= depthLength;
        trackingDepth[2] /= depthLength;

        const float strafeComponent =
            recenteredWorldDelta[0] * trackingRight[0] +
            recenteredWorldDelta[2] * trackingRight[2];
        const float depthComponent =
            recenteredWorldDelta[0] * trackingDepth[0] +
            recenteredWorldDelta[2] * trackingDepth[2];

        scaledTrackingTranslation[0] =
            trackingRight[0] * strafeComponent *
                kOpenXRHeadTranslationWorldScale +
            trackingDepth[0] * depthComponent *
                kOpenXRHeadDepthTranslationWorldScale;
        scaledTrackingTranslation[1] =
            recenteredWorldDelta[1] * kOpenXRHeadTranslationWorldScale;
        scaledTrackingTranslation[2] =
            trackingRight[2] * strafeComponent *
                kOpenXRHeadTranslationWorldScale +
            trackingDepth[2] * depthComponent *
                kOpenXRHeadDepthTranslationWorldScale;

        return IsFiniteVector(scaledTrackingTranslation, 3);
    }

    bool PublishOpenXRHeadPoseFromLocatedViews(const XrView* locatedViews)
    {
        if (!kOpenXRUseLocatedViewPoseAsCameraPose || !locatedViews)
            return false;

        const float centerPosition[3]{
            (locatedViews[0].pose.position.x +
                locatedViews[1].pose.position.x) * 0.5f,
            (locatedViews[0].pose.position.y +
                locatedViews[1].pose.position.y) * 0.5f,
            (locatedViews[0].pose.position.z +
                locatedViews[1].pose.position.z) * 0.5f
        };
        if (!IsFiniteVector(centerPosition, 3))
        {
            InterlockedIncrement(&gOpenXRHeadPoseInvalidSamples);
            return false;
        }

        Quaternion current{};
        current.x = locatedViews[0].pose.orientation.x;
        current.y = locatedViews[0].pose.orientation.y;
        current.z = locatedViews[0].pose.orientation.z;
        current.w = locatedViews[0].pose.orientation.w;
        if (!NormalizeOpenXRQuaternion(current))
        {
            InterlockedIncrement(&gOpenXRHeadPoseInvalidSamples);
            return false;
        }

        const LONG requestedRecenter =
            InterlockedCompareExchange(
                &gOpenXRHeadPoseRecenterRequests,
                0,
                0);
        if (!gOpenXRHeadPoseCenterValid ||
            requestedRecenter !=
                InterlockedCompareExchange(
                    &gOpenXRHeadPoseRecenterSerial,
                    0,
                    0))
        {
            gOpenXRHeadPoseCenterOrientation = current;
            gOpenXRHeadPoseCenterPosition[0] = centerPosition[0];
            gOpenXRHeadPoseCenterPosition[1] = centerPosition[1];
            gOpenXRHeadPoseCenterPosition[2] = centerPosition[2];
            gOpenXRHeadPoseCenterValid = true;
            InterlockedExchange(
                &gOpenXRHeadPoseRecenterSerial,
                requestedRecenter);
            KAI_Log("[OPENXR-HEAD-POSE-RECENTER] Serial=%ld CenterPos=(%.6f %.6f %.6f) CenterQuat=(%.6f %.6f %.6f %.6f) Source=XR_LOCATE_VIEWS_CENTER_EYE_PAIR CameraPoseBackend=%s HeadsetAgnostic=YES",
                static_cast<long>(requestedRecenter),
                gOpenXRHeadPoseCenterPosition[0],
                gOpenXRHeadPoseCenterPosition[1],
                gOpenXRHeadPoseCenterPosition[2],
                gOpenXRHeadPoseCenterOrientation.x,
                gOpenXRHeadPoseCenterOrientation.y,
                gOpenXRHeadPoseCenterOrientation.z,
                gOpenXRHeadPoseCenterOrientation.w,
                kOpenXRHeadPoseBackendName);
        }

        Quaternion relative =
            MultiplyOpenXRQuaternions(
                ConjugateOpenXRQuaternion(gOpenXRHeadPoseCenterOrientation),
                current);
        if (!NormalizeOpenXRQuaternion(relative))
        {
            InterlockedIncrement(&gOpenXRHeadPoseInvalidSamples);
            return false;
        }

        const float recenteredWorldDelta[3]{
            centerPosition[0] - gOpenXRHeadPoseCenterPosition[0],
            centerPosition[1] - gOpenXRHeadPoseCenterPosition[1],
            centerPosition[2] - gOpenXRHeadPoseCenterPosition[2]
        };
        float scaledTrackingTranslation[3]{};
        if (!BuildYawAwareScaledTrackingTranslation(
                relative,
                recenteredWorldDelta,
                scaledTrackingTranslation))
        {
            InterlockedIncrement(&gOpenXRHeadPoseInvalidSamples);
            return false;
        }

        HeadsetPose candidate{};
        candidate.orientationQuaternion[0] = relative.x;
        candidate.orientationQuaternion[1] = relative.y;
        candidate.orientationQuaternion[2] = relative.z;
        candidate.orientationQuaternion[3] = relative.w;
        candidate.useOrientationQuaternion = true;
        memcpy(
            candidate.rawOpenXRTrackingDeltaMeters,
            recenteredWorldDelta,
            sizeof(candidate.rawOpenXRTrackingDeltaMeters));
        candidate.hasRawOpenXRTrackingDeltaMeters = true;
        candidate.localTranslation[0] = scaledTrackingTranslation[0];
        candidate.localTranslation[1] = scaledTrackingTranslation[1];
        candidate.localTranslation[2] = scaledTrackingTranslation[2];
        candidate.valid =
            IsFiniteVector(candidate.orientationQuaternion, 4) &&
            IsFiniteVector(candidate.localTranslation, 3);
        if (!candidate.valid)
        {
            InterlockedIncrement(&gOpenXRHeadPoseInvalidSamples);
            return false;
        }

        InterlockedIncrement(&gOpenXRHeadPoseSeq);
        gOpenXRLatestHeadPose = candidate;
        InterlockedIncrement(&gOpenXRHeadPoseSeq);
        InterlockedIncrement(&gOpenXRHeadPoseSamples);
        return true;
    }

    bool TryReadOpenXRHeadPose(HeadsetPose& pose)
    {
        if (!kOpenXRUseLocatedViewPoseAsCameraPose)
            return false;

        const LONG first =
            InterlockedCompareExchange(&gOpenXRHeadPoseSeq, 0, 0);
        if (first == 0 || (first & 1) != 0)
            return false;

        HeadsetPose candidate = gOpenXRLatestHeadPose;
        const LONG second =
            InterlockedCompareExchange(&gOpenXRHeadPoseSeq, 0, 0);
        if (first != second || (second & 1) != 0 || !candidate.valid)
        {
            InterlockedIncrement(&gOpenXRHeadPoseInvalidSamples);
            return false;
        }

        pose = candidate;
        return true;
    }

    OpenXRGameFrameCopyResult CopyGameBackBufferToOpenXREyeTexture(
        IDXGISwapChain* swapChain,
        ID3D11Texture2D* acquiredTexture,
        ID3D11RenderTargetView* acquiredRTV,
        ID3D11Device* renderDevice,
        ID3D11DeviceContext* renderContext,
        const D3D11_TEXTURE2D_DESC& destinationDesc,
        bool destinationDescValid,
        std::uint32_t eyeIndex)
    {
        OpenXRGameFrameCopyResult result{};

        if (!swapChain)
        {
            result.reason = "NO_GAME_SWAPCHAIN";
            result.copyMode = "NONE";
            return result;
        }
        if (!acquiredTexture || !renderDevice || !renderContext ||
            !destinationDescValid)
        {
            result.reason = "MISSING_DESTINATION_TEXTURE_OR_CONTEXT";
            result.copyMode = "NONE";
            return result;
        }

        result.attempted = true;
        InterlockedIncrement(&gOpenXRGameFrameCopyAttempts);

        ID3D11Texture2D* gameBackBuffer = nullptr;
        result.getBufferResult =
            swapChain->GetBuffer(
                0,
                __uuidof(ID3D11Texture2D),
                reinterpret_cast<void**>(&gameBackBuffer));
        if (FAILED(result.getBufferResult) || !gameBackBuffer)
        {
            result.reason = "GET_GAME_BACKBUFFER_FAILED";
            InterlockedIncrement(&gOpenXRGameFrameCopyFailures);
            return result;
        }

        D3D11_TEXTURE2D_DESC sourceDesc{};
        gameBackBuffer->GetDesc(&sourceDesc);

        result.sourceFormat = sourceDesc.Format;
        result.sourceWidth = sourceDesc.Width;
        result.sourceHeight = sourceDesc.Height;
        result.sourceSamples = sourceDesc.SampleDesc.Count;
        result.destinationFormat = destinationDesc.Format;
        result.destinationWidth = destinationDesc.Width;
        result.destinationHeight = destinationDesc.Height;
        result.destinationSamples = destinationDesc.SampleDesc.Count;

        ID3D11Device* sourceDevice = nullptr;
        gameBackBuffer->GetDevice(&sourceDevice);
        result.sameDevice = sourceDevice == renderDevice;

        const bool sourceMSAA = sourceDesc.SampleDesc.Count > 1;
        const bool destinationMSAA = destinationDesc.SampleDesc.Count > 1;
        const bool sourceHDR = IsHdrDxgiFormat(sourceDesc.Format);
        const bool destinationHDR = IsHdrDxgiFormat(destinationDesc.Format);
        const bool formatsCompatible =
            IsDirectCopyCompatibleColorFormat(
                sourceDesc.Format,
                destinationDesc.Format);

        if (!result.sameDevice)
        {
            result.reason = "SOURCE_DESTINATION_DEVICE_MISMATCH";
            result.copyMode = "NONE";
        }
        else if (sourceMSAA || destinationMSAA)
        {
            result.reason = "MSAA_REQUIRES_RESOLVE";
            result.copyMode = "NONE";
        }
        else if (sourceHDR || destinationHDR || gGameSwapChainHDRLikely)
        {
            result.reason = "HDR_REQUIRES_TONEMAP_SHADER";
            result.copyMode = "NONE";
        }
        else if (!formatsCompatible)
        {
            result.reason = "INCOMPATIBLE_DIRECT_COPY_FORMATS";
            result.copyMode = "NONE";
        }
        else
        {
            if (acquiredRTV &&
                RenderOpenXRGameFrameBlit(
                    renderDevice,
                    renderContext,
                    gameBackBuffer,
                    acquiredRTV,
                    sourceDesc,
                    destinationDesc,
                    eyeIndex,
                    result))
            {
                InterlockedIncrement(&gOpenXRGameFrameCopySuccesses);
            }
            else
            {
                InterlockedIncrement(&gOpenXRGameFrameBlitFallbacks);
                result.copyWidth =
                    std::min(sourceDesc.Width, destinationDesc.Width);
                result.copyHeight =
                    std::min(sourceDesc.Height, destinationDesc.Height);
                result.destinationX =
                    destinationDesc.Width > result.copyWidth ?
                        (destinationDesc.Width - result.copyWidth) / 2 :
                        0;
                result.destinationY =
                    destinationDesc.Height > result.copyHeight ?
                        (destinationDesc.Height - result.copyHeight) / 2 :
                        0;

                D3D11_BOX sourceBox{};
                sourceBox.left = 0;
                sourceBox.top = 0;
                sourceBox.front = 0;
                sourceBox.right = result.copyWidth;
                sourceBox.bottom = result.copyHeight;
                sourceBox.back = 1;

                __try
                {
                    renderContext->CopySubresourceRegion(
                        acquiredTexture,
                        0,
                        result.destinationX,
                        result.destinationY,
                        0,
                        gameBackBuffer,
                        0,
                        &sourceBox);
                    result.copied = true;
                    result.scaled = false;
                    result.reason = "COPIED_CENTER_UNSCALED_FALLBACK";
                    result.copyMode = "CENTER_UNSCALED_COPY_FALLBACK";
                    InterlockedIncrement(&gOpenXRGameFrameCopySuccesses);
                }
                __except (EXCEPTION_EXECUTE_HANDLER)
                {
                    result.reason = "EXCEPTION_DURING_COPY";
                    result.copyMode = "CENTER_UNSCALED_COPY_FALLBACK";
                }
            }
        }

        if (!result.copied)
            InterlockedIncrement(&gOpenXRGameFrameCopyFailures);
        if (sourceDevice)
            sourceDevice->Release();
        gameBackBuffer->Release();
        return result;
    }

    void ProbeOpenXRTransientSingleEmptyFrameIfReady(IDXGISwapChain* swapChain)
    {
        const bool swapchainImageProbeOk =
            InterlockedCompareExchange(
                &gOpenXRSwapchainAcquireReleaseProbeSuccesses,
                0,
                0) > 0 &&
            InterlockedCompareExchange(
                &gOpenXRSwapchainImageWriteProbeSuccesses,
                0,
                0) > 0 &&
            InterlockedCompareExchange(
                &gOpenXRSwapchainImageReadbackProbeSuccesses,
                0,
                0) > 0 &&
            InterlockedCompareExchange(
                &gOpenXRSwapchainAcquireReleaseProbeFailures,
                0,
                0) == 0 &&
            InterlockedCompareExchange(
                &gOpenXRSwapchainImageWriteProbeFailures,
                0,
                0) == 0 &&
            InterlockedCompareExchange(
                &gOpenXRSwapchainImageReadbackProbeFailures,
                0,
                0) == 0;
        const bool sessionBegunBeforeProbe = IsOpenXRSessionBegun();
        const LONG submittedFrameCount =
            InterlockedCompareExchange(&gOpenXRFrameEnds, 0, 0);
        const bool frameTargetOpen =
            kOpenXRSubmitProjectionFramesUntilShutdown ||
            submittedFrameCount < kOpenXRHeldDiagnosticProjectionFrameTarget;
        const bool canBeginNow =
            !sessionBegunBeforeProbe &&
            gOpenXRSessionState == XR_SESSION_STATE_READY;
        const bool canSubmitExistingSession =
            sessionBegunBeforeProbe &&
            frameTargetOpen;
        const bool ready =
            kOpenXRTransientSingleEmptyFrameProbeEnabled &&
            gOpenXRSession != XR_NULL_HANDLE &&
            (canBeginNow || canSubmitExistingSession) &&
            gOpenXRColorSwapchainsReady &&
            swapchainImageProbeOk;

        if (!ready)
        {
            const LONG skipLogIndex = InterlockedIncrement(&gOpenXRFrameLogs);
            if (skipLogIndex <= 12 || skipLogIndex % 120 == 0)
            {
                KAI_Log("[OPENXR-HELD-PROJECTION-FRAME] Probe=SKIPPED LogIndex=%ld Enabled=%s Session=%p SessionState=%d(%s) SessionBegun=%s SubmittedFrames=%ld FramePolicy=%s FrameTarget=%ld FrameTargetOpen=%s SwapchainsReady=%s SwapchainImageProbeOk=%s BeginSessionPolicy=HELD_REPEATED_PROJECTION_LAYER FrameWait=NO FrameBegin=NO FrameEnd=NO PoseLocate=NO Layers=0 EndSessionPolicy=ONLY_ON_STOPPING HeadsetAgnostic=YES",
                    static_cast<long>(skipLogIndex),
                    kOpenXRTransientSingleEmptyFrameProbeEnabled ?
                        "YES" :
                        "NO",
                    gOpenXRSession,
                    static_cast<int>(gOpenXRSessionState),
                    SessionStateName(gOpenXRSessionState),
                    sessionBegunBeforeProbe ? "YES" : "NO",
                    static_cast<long>(submittedFrameCount),
                    kOpenXRSubmitProjectionFramesUntilShutdown ?
                        "UNTIL_SHUTDOWN" :
                        "BOUNDED_DIAGNOSTIC",
                    static_cast<long>(kOpenXRHeldDiagnosticProjectionFrameTarget),
                    frameTargetOpen ? "YES" : "NO",
                    gOpenXRColorSwapchainsReady ? "YES" : "NO",
                    swapchainImageProbeOk ? "YES" : "NO");
            }
            return;
        }

        if (InterlockedCompareExchange(&gOpenXRFrameSubmitBusy, 1, 0) != 0)
            return;

        const LONG frameLogIndex = InterlockedIncrement(&gOpenXRFrameLogs);
        const LONG submittedFrameIndex = submittedFrameCount + 1;
        const bool logDetailedFrame =
            submittedFrameIndex <= 16 ||
            submittedFrameIndex % 60 == 0 ||
            frameLogIndex <= 16 ||
            frameLogIndex % 60 == 0;

        InterlockedIncrement(&gOpenXRTransientBeginEndHandshakeAttempts);
        const XrSessionState sessionStateAtBegin = gOpenXRSessionState;

        XrSessionBeginInfo beginInfo{ XR_TYPE_SESSION_BEGIN_INFO };
        beginInfo.primaryViewConfigurationType =
            XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;

        XrResult beginResult = XR_SUCCESS;
        bool beginOk = true;
        if (!sessionBegunBeforeProbe)
        {
            InterlockedIncrement(&gOpenXRBeginSessionAttempts);
            beginResult = xrBeginSession(gOpenXRSession, &beginInfo);
            beginOk = XR_SUCCEEDED(beginResult);
            if (beginOk)
                InterlockedExchange(&gOpenXRSessionBegun, 1);
            else
                InterlockedIncrement(&gOpenXRBeginSessionFailures);
        }

        XrResult waitResult = XR_ERROR_VALIDATION_FAILURE;
        XrResult beginFrameResult = XR_ERROR_VALIDATION_FAILURE;
        XrResult endFrameResult = XR_ERROR_VALIDATION_FAILURE;
        XrFrameState frameState{ XR_TYPE_FRAME_STATE };
        XrViewState viewState{ XR_TYPE_VIEW_STATE };
        XrView locatedViews[2]{
            { XR_TYPE_VIEW },
            { XR_TYPE_VIEW }
        };
        XrCompositionLayerProjectionView projectionViews[2]{
            { XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW },
            { XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW }
        };
        XrCompositionLayerProjection projectionLayer{
            XR_TYPE_COMPOSITION_LAYER_PROJECTION
        };
        const XrCompositionLayerBaseHeader* projectionLayers[1]{
            reinterpret_cast<const XrCompositionLayerBaseHeader*>(
                &projectionLayer)
        };
        std::uint32_t locatedViewCount = 0;
        XrResult locateViewsResult = XR_ERROR_VALIDATION_FAILURE;
        XrResult projectionAcquireResults[2]{
            XR_ERROR_VALIDATION_FAILURE,
            XR_ERROR_VALIDATION_FAILURE
        };
        XrResult projectionWaitResults[2]{
            XR_ERROR_VALIDATION_FAILURE,
            XR_ERROR_VALIDATION_FAILURE
        };
        XrResult projectionReleaseResults[2]{
            XR_ERROR_VALIDATION_FAILURE,
            XR_ERROR_VALIDATION_FAILURE
        };
        std::uint32_t projectionImageIndices[2]{
            0xFFFFFFFFu,
            0xFFFFFFFFu
        };
        HRESULT projectionRTVResults[2]{ E_FAIL, E_FAIL };
        HRESULT projectionFallbackRTVResults[2]{ E_FAIL, E_FAIL };
        DXGI_FORMAT projectionPrimaryRTVFormats[2]{
            DXGI_FORMAT_UNKNOWN,
            DXGI_FORMAT_UNKNOWN
        };
        DXGI_FORMAT projectionFallbackRTVFormats[2]{
            DXGI_FORMAT_UNKNOWN,
            DXGI_FORMAT_UNKNOWN
        };
        OpenXRGameFrameCopyResult gameFrameCopyResults[2]{};
        bool waitOk = false;
        bool locateViewsOk = false;
        bool beginFrameOk = false;
        bool endFrameOk = false;
        bool projectionLayerReady = false;
        bool anyGameFrameCopied = false;
        bool allGameFramesCopied = true;
        bool monoscopicProjectionPoseApplied = false;
        const bool useMonoscopicProjectionPose =
            kOpenXRUseMonoscopicProjectionPoseForCopiedGameFrame;
        const float projectionFovScale = GetProjectionFovScale();
        const float projectionTopFovScale =
            GetProjectionTopFovScale();
        const float projectionBottomFovScale =
            GetProjectionBottomFovScale();
        XrPosef monoscopicProjectionPose{};
        XrFovf monoscopicProjectionFov{};
        if (beginOk)
        {
            XrFrameWaitInfo waitInfo{ XR_TYPE_FRAME_WAIT_INFO };
            waitResult = xrWaitFrame(gOpenXRSession, &waitInfo, &frameState);
            waitOk = XR_SUCCEEDED(waitResult);
            if (waitOk)
            {
                InterlockedIncrement(&gOpenXRFrameWaits);
                gOpenXRLastPredictedDisplayTime =
                    frameState.predictedDisplayTime;
                gOpenXRLastPredictedDisplayPeriod =
                    frameState.predictedDisplayPeriod;
                gOpenXRLastShouldRender = frameState.shouldRender == XR_TRUE;
            }
            else
            {
                InterlockedIncrement(&gOpenXRFrameFailures);
            }
        }

        XrSpace locateSpace = XR_NULL_HANDLE;
        const char* locateSpaceName = "NONE";
        if (gOpenXRLocalSpace != XR_NULL_HANDLE)
        {
            locateSpace = gOpenXRLocalSpace;
            locateSpaceName = "LOCAL";
        }
        else if (gOpenXRStageSpace != XR_NULL_HANDLE)
        {
            locateSpace = gOpenXRStageSpace;
            locateSpaceName = "STAGE";
        }

        if (beginOk && waitOk && locateSpace != XR_NULL_HANDLE)
        {
            InterlockedIncrement(&gOpenXRViewLocateAttempts);
            XrViewLocateInfo locateInfo{ XR_TYPE_VIEW_LOCATE_INFO };
            locateInfo.viewConfigurationType =
                XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            locateInfo.displayTime = frameState.predictedDisplayTime;
            locateInfo.space = locateSpace;

            locateViewsResult =
                xrLocateViews(
                    gOpenXRSession,
                    &locateInfo,
                    &viewState,
                    2,
                    &locatedViewCount,
                    locatedViews);
            locateViewsOk =
                XR_SUCCEEDED(locateViewsResult) &&
                locatedViewCount == 2;
            if (locateViewsOk)
            {
                InterlockedIncrement(&gOpenXRViewLocateSuccesses);
                PublishOpenXRHeadPoseFromLocatedViews(locatedViews);
            }
            else
            {
                InterlockedIncrement(&gOpenXRViewLocateFailures);
            }
        }
        else if (beginOk && waitOk)
        {
            InterlockedIncrement(&gOpenXRViewLocateAttempts);
            InterlockedIncrement(&gOpenXRViewLocateFailures);
        }

        if (beginOk && waitOk)
        {
            XrFrameBeginInfo frameBeginInfo{ XR_TYPE_FRAME_BEGIN_INFO };
            beginFrameResult =
                xrBeginFrame(gOpenXRSession, &frameBeginInfo);
            beginFrameOk = XR_SUCCEEDED(beginFrameResult);
            if (beginFrameOk)
                InterlockedIncrement(&gOpenXRFrameBegins);
            else
                InterlockedIncrement(&gOpenXRFrameFailures);
        }

        if (beginOk && waitOk && beginFrameOk)
        {
            bool projectionEyesOk = locateViewsOk;
            bool projectionEyesCleared = locateViewsOk;
            if (locateViewsOk)
            {
                InterlockedIncrement(&gOpenXRProjectionLayerAttempts);
                if (useMonoscopicProjectionPose)
                {
                    BuildMonoscopicProjectionPoseAndFov(
                        locatedViews,
                        monoscopicProjectionPose,
                        monoscopicProjectionFov);
                    monoscopicProjectionPoseApplied = true;
                }
            }

            for (std::uint32_t eye = 0;
                locateViewsOk && eye < kOpenXRStereoEyeCount;
                ++eye)
            {
                XrSwapchainImageAcquireInfo acquireInfo{
                    XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO
                };
                projectionAcquireResults[eye] =
                    xrAcquireSwapchainImage(
                        gOpenXRColorSwapchains[eye],
                        &acquireInfo,
                        &projectionImageIndices[eye]);

                ID3D11Texture2D* acquiredTexture = nullptr;
                ID3D11Device* acquiredTextureDevice = nullptr;
                ID3D11DeviceContext* acquiredTextureContext = nullptr;
                ID3D11RenderTargetView* acquiredRTV = nullptr;
                bool textureDescValid = false;
                D3D11_TEXTURE2D_DESC textureDesc{};
                DXGI_FORMAT primaryRTVFormat = DXGI_FORMAT_UNKNOWN;
                DXGI_FORMAT fallbackRTVFormat = DXGI_FORMAT_UNKNOWN;
                bool clearOk = false;

                if (XR_SUCCEEDED(projectionAcquireResults[eye]))
                {
                    XrSwapchainImageWaitInfo waitInfo{
                        XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO
                    };
                    waitInfo.timeout = kOpenXRSwapchainImageWaitTimeoutNs;
                    projectionWaitResults[eye] =
                        xrWaitSwapchainImage(
                            gOpenXRColorSwapchains[eye],
                            &waitInfo);

                    if (XR_SUCCEEDED(projectionWaitResults[eye]) &&
                        projectionImageIndices[eye] <
                            gOpenXRColorSwapchainImageCounts[eye] &&
                        projectionImageIndices[eye] <
                            kOpenXRSwapchainImageCapacity)
                    {
                        acquiredTexture =
                            gOpenXRColorSwapchainImageTextures
                                [eye][projectionImageIndices[eye]];
                    }

                    if (acquiredTexture)
                    {
                        acquiredTexture->GetDesc(&textureDesc);
                        textureDescValid = true;
                        acquiredTexture->GetDevice(&acquiredTextureDevice);
                        if (acquiredTextureDevice)
                        {
                            acquiredTextureDevice->GetImmediateContext(
                                &acquiredTextureContext);
                        }
                    }

                    ID3D11Device* renderDevice =
                        acquiredTextureDevice ?
                            acquiredTextureDevice :
                            gGameD3D11DeviceForOpenXRSession;
                    ID3D11DeviceContext* renderContext =
                        acquiredTextureContext;
                    if (!renderContext && renderDevice)
                    {
                        renderDevice->GetImmediateContext(&renderContext);
                    }

                    if (renderDevice && renderContext && acquiredTexture)
                    {
                        ResolveTypedColorViewFormats(
                            textureDescValid ?
                                textureDesc.Format :
                                DXGI_FORMAT_UNKNOWN,
                            static_cast<DXGI_FORMAT>(
                                gOpenXRSelectedColorSwapchainFormat),
                            &primaryRTVFormat,
                            &fallbackRTVFormat);
                        projectionPrimaryRTVFormats[eye] = primaryRTVFormat;
                        projectionFallbackRTVFormats[eye] = fallbackRTVFormat;

                        D3D11_RENDER_TARGET_VIEW_DESC rtvDesc{};
                        rtvDesc.Format = primaryRTVFormat;
                        if (textureDescValid &&
                            textureDesc.SampleDesc.Count > 1)
                        {
                            rtvDesc.ViewDimension =
                                D3D11_RTV_DIMENSION_TEXTURE2DMS;
                        }
                        else
                        {
                            rtvDesc.ViewDimension =
                                D3D11_RTV_DIMENSION_TEXTURE2D;
                            rtvDesc.Texture2D.MipSlice = 0;
                        }

                        projectionRTVResults[eye] =
                            renderDevice->CreateRenderTargetView(
                                acquiredTexture,
                                &rtvDesc,
                                &acquiredRTV);
                        if (FAILED(projectionRTVResults[eye]) &&
                            fallbackRTVFormat != DXGI_FORMAT_UNKNOWN)
                        {
                            rtvDesc.Format = fallbackRTVFormat;
                            projectionFallbackRTVResults[eye] =
                                renderDevice->CreateRenderTargetView(
                                    acquiredTexture,
                                    &rtvDesc,
                                    &acquiredRTV);
                            if (SUCCEEDED(projectionFallbackRTVResults[eye]))
                                projectionRTVResults[eye] =
                                    projectionFallbackRTVResults[eye];
                        }

                        if (SUCCEEDED(projectionRTVResults[eye]) && acquiredRTV)
                        {
                            const float clearColor[4]{
                                eye == 0 ? 0.35f : 0.02f,
                                eye == 0 ? 0.02f : 0.08f,
                                eye == 0 ? 0.02f : 0.35f,
                                1.0f
                            };
                            renderContext->ClearRenderTargetView(
                                acquiredRTV,
                                clearColor);
                            clearOk = true;
                        }

                        gameFrameCopyResults[eye] =
                            CopyGameBackBufferToOpenXREyeTexture(
                                swapChain,
                                acquiredTexture,
                                acquiredRTV,
                                renderDevice,
                                renderContext,
                                textureDesc,
                                textureDescValid,
                                eye);
                        if (gameFrameCopyResults[eye].copied)
                            anyGameFrameCopied = true;
                        else
                            allGameFramesCopied = false;
                    }

                    XrSwapchainImageReleaseInfo releaseInfo{
                        XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO
                    };
                    projectionReleaseResults[eye] =
                        xrReleaseSwapchainImage(
                            gOpenXRColorSwapchains[eye],
                            &releaseInfo);

                    if (renderContext && renderContext != acquiredTextureContext)
                        renderContext->Release();
                }

                if (acquiredRTV)
                    acquiredRTV->Release();
                if (acquiredTextureContext)
                    acquiredTextureContext->Release();
                if (acquiredTextureDevice)
                    acquiredTextureDevice->Release();

                const bool eyeOk =
                    XR_SUCCEEDED(projectionAcquireResults[eye]) &&
                    XR_SUCCEEDED(projectionWaitResults[eye]) &&
                    XR_SUCCEEDED(projectionReleaseResults[eye]);
                if (!eyeOk)
                    projectionEyesOk = false;
                if (!clearOk)
                    projectionEyesCleared = false;

                projectionViews[eye].pose =
                    monoscopicProjectionPose;
                const XrFovf baseProjectionFov =
                    monoscopicProjectionFov;
                projectionViews[eye].fov =
                    ScaleProjectionFov(
                        baseProjectionFov,
                        projectionFovScale,
                        projectionTopFovScale,
                        projectionBottomFovScale);
                projectionViews[eye].subImage.swapchain =
                    gOpenXRColorSwapchains[eye];
                projectionViews[eye].subImage.imageRect.offset = { 0, 0 };
                projectionViews[eye].subImage.imageRect.extent = {
                    static_cast<std::int32_t>(gOpenXREyeRecommendedWidth),
                    static_cast<std::int32_t>(gOpenXREyeRecommendedHeight)
                };
                projectionViews[eye].subImage.imageArrayIndex = 0;
            }

            projectionLayer.layerFlags = 0;
            projectionLayer.space = locateSpace;
            projectionLayer.viewCount = kOpenXRStereoEyeCount;
            projectionLayer.views = projectionViews;
            projectionLayerReady =
                locateViewsOk && projectionEyesOk && projectionEyesCleared;
            if (!anyGameFrameCopied)
                allGameFramesCopied = false;
            if (projectionLayerReady)
                InterlockedIncrement(&gOpenXRProjectionLayerSuccesses);
            else if (locateViewsOk)
                InterlockedIncrement(&gOpenXRProjectionLayerFailures);

            XrFrameEndInfo frameEndInfo{ XR_TYPE_FRAME_END_INFO };
            frameEndInfo.displayTime = frameState.predictedDisplayTime;
            frameEndInfo.environmentBlendMode =
                gOpenXREnvironmentBlendModeValid ?
                    gOpenXREnvironmentBlendMode :
                    XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
            frameEndInfo.layerCount = projectionLayerReady ? 1 : 0;
            frameEndInfo.layers =
                projectionLayerReady ? projectionLayers : nullptr;

            endFrameResult = xrEndFrame(gOpenXRSession, &frameEndInfo);
            endFrameOk = XR_SUCCEEDED(endFrameResult);
            if (endFrameOk)
                InterlockedIncrement(&gOpenXRFrameEnds);
            else
                InterlockedIncrement(&gOpenXRFrameFailures);
        }

        const bool probeOk =
            beginOk &&
            waitOk &&
            locateViewsOk &&
            beginFrameOk &&
            projectionLayerReady &&
            endFrameOk;
        if (probeOk)
            InterlockedIncrement(&gOpenXRTransientBeginEndHandshakeSuccesses);
        else
            InterlockedIncrement(&gOpenXRTransientBeginEndHandshakeFailures);

        if (logDetailedFrame)
        {
            KAI_Log("[OPENXR-VIEW-LOCATE] LogIndex=%ld Result=%d Success=%s Space=%s ViewCount=%u ViewStateFlags=0x%016llX PositionValid=%s OrientationValid=%s PositionTracked=%s OrientationTracked=%s PredictedDisplayTime=%lld Eye0Pos=(%.6f %.6f %.6f) Eye0Quat=(%.6f %.6f %.6f %.6f) Eye0Fov=(L %.6f R %.6f U %.6f D %.6f) Eye1Pos=(%.6f %.6f %.6f) Eye1Quat=(%.6f %.6f %.6f %.6f) Eye1Fov=(L %.6f R %.6f U %.6f D %.6f) Layers=0 ProjectionLayer=NO HeadsetAgnostic=YES",
                static_cast<long>(frameLogIndex),
                static_cast<int>(locateViewsResult),
                locateViewsOk ? "YES" : "NO",
                locateSpaceName,
                static_cast<unsigned int>(locatedViewCount),
                static_cast<unsigned long long>(viewState.viewStateFlags),
                (viewState.viewStateFlags &
                    XR_VIEW_STATE_POSITION_VALID_BIT) != 0 ? "YES" : "NO",
                (viewState.viewStateFlags &
                    XR_VIEW_STATE_ORIENTATION_VALID_BIT) != 0 ? "YES" : "NO",
                (viewState.viewStateFlags &
                    XR_VIEW_STATE_POSITION_TRACKED_BIT) != 0 ? "YES" : "NO",
                (viewState.viewStateFlags &
                    XR_VIEW_STATE_ORIENTATION_TRACKED_BIT) != 0 ? "YES" : "NO",
                static_cast<long long>(gOpenXRLastPredictedDisplayTime),
                locatedViews[0].pose.position.x,
                locatedViews[0].pose.position.y,
                locatedViews[0].pose.position.z,
                locatedViews[0].pose.orientation.x,
                locatedViews[0].pose.orientation.y,
                locatedViews[0].pose.orientation.z,
                locatedViews[0].pose.orientation.w,
                locatedViews[0].fov.angleLeft,
                locatedViews[0].fov.angleRight,
                locatedViews[0].fov.angleUp,
                locatedViews[0].fov.angleDown,
                locatedViews[1].pose.position.x,
                locatedViews[1].pose.position.y,
                locatedViews[1].pose.position.z,
                locatedViews[1].pose.orientation.x,
                locatedViews[1].pose.orientation.y,
                locatedViews[1].pose.orientation.z,
                locatedViews[1].pose.orientation.w,
                locatedViews[1].fov.angleLeft,
                locatedViews[1].fov.angleRight,
                locatedViews[1].fov.angleUp,
                locatedViews[1].fov.angleDown);

            KAI_Log("[OPENXR-GAME-FRAME-COPY] LogIndex=%ld AnyCopied=%s AllCopied=%s Attempts=%ld Successes=%ld Failures=%ld BlitAttempts=%ld BlitSuccesses=%ld BlitFailures=%ld BlitFallbacks=%ld SwapChain=%p PreferredCopyMode=%s FallbackCopyMode=CENTER_UNSCALED_COPY_SUBRESOURCE_REGION RedBlueLetterbox=NO AspectFillCrop=%s HeadsetViewZoom=%.3f MonoOnly=YES LeftUVScale=(%.6f %.6f) LeftUVOffset=(%.6f %.6f) RightUVScale=(%.6f %.6f) RightUVOffset=(%.6f %.6f) LeftCopied=%s LeftReason=%s LeftMode=%s LeftScaled=%s LeftShaderBlit=%s LeftGetBuffer=0x%08lX LeftShaderSetup=0x%08lX LeftSourceTexture=0x%08lX LeftSRV=0x%08lX LeftSameDevice=%s LeftSource=%ux%u %d(%s) Samples=%u LeftDest=%ux%u %d(%s) Samples=%u LeftRect=Dst(%u,%u) Size=%ux%u RightCopied=%s RightReason=%s RightMode=%s RightScaled=%s RightShaderBlit=%s RightGetBuffer=0x%08lX RightShaderSetup=0x%08lX RightSourceTexture=0x%08lX RightSRV=0x%08lX RightSameDevice=%s RightSource=%ux%u %d(%s) Samples=%u RightDest=%ux%u %d(%s) Samples=%u RightRect=Dst(%u,%u) Size=%ux%u GameHDRLikely=%s HDRGuard=YES MSAAGuard=YES HeadsetAgnostic=YES",
                static_cast<long>(frameLogIndex),
                anyGameFrameCopied ? "YES" : "NO",
                allGameFramesCopied ? "YES" : "NO",
                static_cast<long>(
                    InterlockedCompareExchange(
                        &gOpenXRGameFrameCopyAttempts,
                        0,
                        0)),
                static_cast<long>(
                    InterlockedCompareExchange(
                        &gOpenXRGameFrameCopySuccesses,
                        0,
                        0)),
                static_cast<long>(
                    InterlockedCompareExchange(
                        &gOpenXRGameFrameCopyFailures,
                        0,
                        0)),
                static_cast<long>(
                    InterlockedCompareExchange(
                        &gOpenXRGameFrameBlitAttempts,
                        0,
                        0)),
                static_cast<long>(
                    InterlockedCompareExchange(
                        &gOpenXRGameFrameBlitSuccesses,
                        0,
                        0)),
                static_cast<long>(
                    InterlockedCompareExchange(
                        &gOpenXRGameFrameBlitFailures,
                        0,
                        0)),
                static_cast<long>(
                    InterlockedCompareExchange(
                        &gOpenXRGameFrameBlitFallbacks,
                        0,
                        0)),
                swapChain,
                kOpenXRUseAspectFillForGameFrameBlit ?
                    "ASPECT_FILL_CROP_SHADER_BLIT" :
                    "FULL_SOURCE_NO_UV_CROP_SHADER_BLIT",
                kOpenXRUseAspectFillForGameFrameBlit ? "YES" : "NO",
                gameFrameCopyResults[0].headsetViewZoom,
                gameFrameCopyResults[0].uvScaleX,
                gameFrameCopyResults[0].uvScaleY,
                gameFrameCopyResults[0].uvOffsetX,
                gameFrameCopyResults[0].uvOffsetY,
                gameFrameCopyResults[1].uvScaleX,
                gameFrameCopyResults[1].uvScaleY,
                gameFrameCopyResults[1].uvOffsetX,
                gameFrameCopyResults[1].uvOffsetY,
                gameFrameCopyResults[0].copied ? "YES" : "NO",
                gameFrameCopyResults[0].reason,
                gameFrameCopyResults[0].copyMode,
                gameFrameCopyResults[0].scaled ? "YES" : "NO",
                gameFrameCopyResults[0].usedShaderBlit ? "YES" : "NO",
                static_cast<unsigned long>(
                    gameFrameCopyResults[0].getBufferResult),
                static_cast<unsigned long>(
                    gameFrameCopyResults[0].shaderSetupResult),
                static_cast<unsigned long>(
                    gameFrameCopyResults[0].sourceTextureResult),
                static_cast<unsigned long>(
                    gameFrameCopyResults[0].sourceSRVResult),
                gameFrameCopyResults[0].sameDevice ? "YES" : "NO",
                gameFrameCopyResults[0].sourceWidth,
                gameFrameCopyResults[0].sourceHeight,
                static_cast<int>(gameFrameCopyResults[0].sourceFormat),
                DxgiFormatName(gameFrameCopyResults[0].sourceFormat),
                gameFrameCopyResults[0].sourceSamples,
                gameFrameCopyResults[0].destinationWidth,
                gameFrameCopyResults[0].destinationHeight,
                static_cast<int>(gameFrameCopyResults[0].destinationFormat),
                DxgiFormatName(gameFrameCopyResults[0].destinationFormat),
                gameFrameCopyResults[0].destinationSamples,
                gameFrameCopyResults[0].destinationX,
                gameFrameCopyResults[0].destinationY,
                gameFrameCopyResults[0].copyWidth,
                gameFrameCopyResults[0].copyHeight,
                gameFrameCopyResults[1].copied ? "YES" : "NO",
                gameFrameCopyResults[1].reason,
                gameFrameCopyResults[1].copyMode,
                gameFrameCopyResults[1].scaled ? "YES" : "NO",
                gameFrameCopyResults[1].usedShaderBlit ? "YES" : "NO",
                static_cast<unsigned long>(
                    gameFrameCopyResults[1].getBufferResult),
                static_cast<unsigned long>(
                    gameFrameCopyResults[1].shaderSetupResult),
                static_cast<unsigned long>(
                    gameFrameCopyResults[1].sourceTextureResult),
                static_cast<unsigned long>(
                    gameFrameCopyResults[1].sourceSRVResult),
                gameFrameCopyResults[1].sameDevice ? "YES" : "NO",
                gameFrameCopyResults[1].sourceWidth,
                gameFrameCopyResults[1].sourceHeight,
                static_cast<int>(gameFrameCopyResults[1].sourceFormat),
                DxgiFormatName(gameFrameCopyResults[1].sourceFormat),
                gameFrameCopyResults[1].sourceSamples,
                gameFrameCopyResults[1].destinationWidth,
                gameFrameCopyResults[1].destinationHeight,
                static_cast<int>(gameFrameCopyResults[1].destinationFormat),
                DxgiFormatName(gameFrameCopyResults[1].destinationFormat),
                gameFrameCopyResults[1].destinationSamples,
                gameFrameCopyResults[1].destinationX,
                gameFrameCopyResults[1].destinationY,
                gameFrameCopyResults[1].copyWidth,
                gameFrameCopyResults[1].copyHeight,
                gGameSwapChainHDRLikely ? "YES" : "NO");

            KAI_Log("[OPENXR-PROJECTION-LAYER] Ready=%s Attempts=%ld Successes=%ld Failures=%ld LayerCount=%u ProjectionPosePolicy=MONO_CENTER_POSE_IDENTICAL_BOTH_RUNTIME_EYES MonoPoseApplied=%s ProjectionHorizontalFovScale=%.3f ProjectionTopFovScale=%.3f ProjectionBottomFovScale=%.3f LeftRightUniformSqueeze=YES TopBottomIndependent=YES LeftSubmittedPos=(%.6f %.6f %.6f) RightSubmittedPos=(%.6f %.6f %.6f) LeftSubmittedFov=(L %.6f R %.6f U %.6f D %.6f) RightSubmittedFov=(L %.6f R %.6f U %.6f D %.6f) SDRGammaPolicy=%s LeftAcquire=%d LeftWait=%d LeftRelease=%d LeftImage=%u LeftRTV=0x%08lX LeftFallbackRTV=0x%08lX LeftPrimaryRTVFormat=%d(%s) LeftFallbackRTVFormat=%d(%s) RightAcquire=%d RightWait=%d RightRelease=%d RightImage=%u RightRTV=0x%08lX RightFallbackRTV=0x%08lX RightPrimaryRTVFormat=%d(%s) RightFallbackRTVFormat=%d(%s) ImageRect=%ux%u ClearColors=LEFT_RED_RIGHT_BLUE Source=RUNTIME_SWAPCHAIN_IMAGES GameFrameCopied=%s HeadsetAgnostic=YES",
                projectionLayerReady ? "YES" : "NO",
                static_cast<long>(
                    InterlockedCompareExchange(
                        &gOpenXRProjectionLayerAttempts,
                        0,
                        0)),
                static_cast<long>(
                    InterlockedCompareExchange(
                        &gOpenXRProjectionLayerSuccesses,
                        0,
                        0)),
                static_cast<long>(
                    InterlockedCompareExchange(
                        &gOpenXRProjectionLayerFailures,
                        0,
                        0)),
                projectionLayerReady ? 1u : 0u,
                monoscopicProjectionPoseApplied ? "YES" : "NO",
                projectionFovScale,
                projectionTopFovScale,
                projectionBottomFovScale,
                projectionViews[0].pose.position.x,
                projectionViews[0].pose.position.y,
                projectionViews[0].pose.position.z,
                projectionViews[1].pose.position.x,
                projectionViews[1].pose.position.y,
                projectionViews[1].pose.position.z,
                projectionViews[0].fov.angleLeft,
                projectionViews[0].fov.angleRight,
                projectionViews[0].fov.angleUp,
                projectionViews[0].fov.angleDown,
                projectionViews[1].fov.angleLeft,
                projectionViews[1].fov.angleRight,
                projectionViews[1].fov.angleUp,
                projectionViews[1].fov.angleDown,
                kOpenXRUseSDRUnormRTVForGameFrameBlit && !gGameSwapChainHDRLikely ?
                    "SDR_UNORM_RTV_TO_AVOID_DOUBLE_SRGB_GAMMA" :
                    "RUNTIME_SELECTED_RTV_FORMAT",
                static_cast<int>(projectionAcquireResults[0]),
                static_cast<int>(projectionWaitResults[0]),
                static_cast<int>(projectionReleaseResults[0]),
                static_cast<unsigned int>(projectionImageIndices[0]),
                static_cast<unsigned long>(projectionRTVResults[0]),
                static_cast<unsigned long>(projectionFallbackRTVResults[0]),
                static_cast<int>(projectionPrimaryRTVFormats[0]),
                DxgiFormatName(projectionPrimaryRTVFormats[0]),
                static_cast<int>(projectionFallbackRTVFormats[0]),
                DxgiFormatName(projectionFallbackRTVFormats[0]),
                static_cast<int>(projectionAcquireResults[1]),
                static_cast<int>(projectionWaitResults[1]),
                static_cast<int>(projectionReleaseResults[1]),
                static_cast<unsigned int>(projectionImageIndices[1]),
                static_cast<unsigned long>(projectionRTVResults[1]),
                static_cast<unsigned long>(projectionFallbackRTVResults[1]),
                static_cast<int>(projectionPrimaryRTVFormats[1]),
                DxgiFormatName(projectionPrimaryRTVFormats[1]),
                static_cast<int>(projectionFallbackRTVFormats[1]),
                DxgiFormatName(projectionFallbackRTVFormats[1]),
                static_cast<unsigned int>(gOpenXREyeRecommendedWidth),
                static_cast<unsigned int>(gOpenXREyeRecommendedHeight),
                anyGameFrameCopied ? "YES" : "NO");

            KAI_Log("[OPENXR-TRANSIENT-SINGLE-FRAME] Probe=%s LogIndex=%ld FramePolicy=%s BeginResult=%d BeginSuccess=%s WaitResult=%d WaitSuccess=%s LocateViewsResult=%d LocateViewsSuccess=%s LocateSpace=%s LocateViewCount=%u BeginFrameResult=%d BeginFrameSuccess=%s ProjectionLayerReady=%s EndFrameResult=%d EndFrameSuccess=%s Session=%p SessionStateAtBegin=%d(%s) SessionStateAfterFrame=%d(%s) ViewConfiguration=PRIMARY_STEREO SwapchainsReady=%s SwapchainImageProbeOk=%s SessionBegunAfterProbe=%s PredictedDisplayTime=%lld PredictedDisplayPeriod=%lld ShouldRender=%s BlendMode=%d(%s) Layers=%u PoseLocate=YES ProjectionLayer=%s EndSessionPolicy=ONLY_ON_STOPPING HeadsetTakeoverWindow=CONTINUOUS_GAME_FRAME_COPY_LAYER HeadsetAgnostic=YES",
                probeOk ? "OK" : "FAILED",
                static_cast<long>(frameLogIndex),
                kOpenXRSubmitProjectionFramesUntilShutdown ?
                    "UNTIL_SHUTDOWN" :
                    "BOUNDED_DIAGNOSTIC",
                static_cast<int>(beginResult),
                beginOk ? "YES" : "NO",
                static_cast<int>(waitResult),
                waitOk ? "YES" : "NO",
                static_cast<int>(locateViewsResult),
                locateViewsOk ? "YES" : "NO",
                locateSpaceName,
                static_cast<unsigned int>(locatedViewCount),
                static_cast<int>(beginFrameResult),
                beginFrameOk ? "YES" : "NO",
                projectionLayerReady ? "YES" : "NO",
                static_cast<int>(endFrameResult),
                endFrameOk ? "YES" : "NO",
                gOpenXRSession,
                static_cast<int>(sessionStateAtBegin),
                SessionStateName(sessionStateAtBegin),
                static_cast<int>(gOpenXRSessionState),
                SessionStateName(gOpenXRSessionState),
                gOpenXRColorSwapchainsReady ? "YES" : "NO",
                swapchainImageProbeOk ? "YES" : "NO",
                IsOpenXRSessionBegun() ? "YES" : "NO",
                static_cast<long long>(gOpenXRLastPredictedDisplayTime),
                static_cast<long long>(gOpenXRLastPredictedDisplayPeriod),
                gOpenXRLastShouldRender ? "YES" : "NO",
                static_cast<int>(
                    gOpenXREnvironmentBlendModeValid ?
                        gOpenXREnvironmentBlendMode :
                        XR_ENVIRONMENT_BLEND_MODE_OPAQUE),
                EnvironmentBlendModeName(
                    gOpenXREnvironmentBlendModeValid ?
                        gOpenXREnvironmentBlendMode :
                        XR_ENVIRONMENT_BLEND_MODE_OPAQUE),
                projectionLayerReady ? 1u : 0u,
                projectionLayerReady ? "YES" : "NO");
        }
        InterlockedExchange(&gOpenXRFrameSubmitBusy, 0);
    }

    bool IsReferenceSpaceSupported(
        const XrReferenceSpaceType* spaces,
        std::uint32_t count,
        XrReferenceSpaceType type)
    {
        if (!spaces)
            return false;

        for (std::uint32_t index = 0; index < count; ++index)
        {
            if (spaces[index] == type)
                return true;
        }

        return false;
    }

    XrResult CreateIdentityReferenceSpace(
        XrSession session,
        XrReferenceSpaceType type,
        XrSpace& space)
    {
        space = XR_NULL_HANDLE;
        if (session == XR_NULL_HANDLE)
            return XR_ERROR_VALIDATION_FAILURE;

        XrReferenceSpaceCreateInfo createInfo{
            XR_TYPE_REFERENCE_SPACE_CREATE_INFO
        };
        createInfo.referenceSpaceType = type;
        createInfo.poseInReferenceSpace.orientation.w = 1.0f;
        return xrCreateReferenceSpace(session, &createInfo, &space);
    }

    void DiscoverOpenXRSwapchainFormats(XrSession session)
    {
        gOpenXRSelectedColorSwapchainFormat = 0;
        gOpenXRSelectedColorSwapchainFormatValid = false;
        gOpenXRPlannedSwapchainSamples =
            gOpenXREyeRecommendedSamples ? gOpenXREyeRecommendedSamples : 1;

        if (session == XR_NULL_HANDLE)
            return;

        InterlockedIncrement(&gOpenXRSwapchainFormatEnumerations);

        std::uint32_t formatCount = 0;
        XrResult result =
            xrEnumerateSwapchainFormats(
                session,
                0,
                &formatCount,
                nullptr);

        std::int64_t formats[64]{};
        constexpr std::uint32_t kFormatCapacity =
            sizeof(formats) / sizeof(formats[0]);
        std::uint32_t writtenFormatCount = 0;
        if (XR_SUCCEEDED(result) && formatCount > 0)
        {
            result =
                xrEnumerateSwapchainFormats(
                    session,
                    (std::min)(formatCount, kFormatCapacity),
                    &writtenFormatCount,
                    formats);
        }

        int bestRank = 1000;
        std::int64_t bestFormat = 0;
        for (std::uint32_t index = 0; index < writtenFormatCount; ++index)
        {
            const int rank = PreferredColorSwapchainFormatRank(formats[index]);
            if (rank < bestRank)
            {
                bestRank = rank;
                bestFormat = formats[index];
            }
        }

        if (XR_SUCCEEDED(result) && bestRank < 1000)
        {
            gOpenXRSelectedColorSwapchainFormat = bestFormat;
            gOpenXRSelectedColorSwapchainFormatValid = true;
        }
        else if (XR_FAILED(result))
        {
            InterlockedIncrement(&gOpenXRSwapchainFormatFailures);
        }

        const bool gameMSAA =
            gGameSwapChainDescValid && gGameSwapChainSampleDesc.Count > 1;
        const bool futureResolveForGameMSAA =
            gameMSAA &&
            gOpenXRPlannedSwapchainSamples < gGameSwapChainSampleDesc.Count;

        KAI_Log("[OPENXR-SWAPCHAIN-FORMAT] Backend=%s Result=%d FormatCount=%u WrittenFormatCount=%u SelectedValid=%s Selected=%lld(%s) PreferredRank=%d SelectionPolicy=%s GameSwapChainDescValid=%s GameBackBufferFormat=%d(%s) GameHDRLikely=%s GameMSAA=%s GameSamples=%u GameQuality=%u ViewConfigValid=%s EyeRecommended=%ux%u RecommendedSamples=%u MaxSamples=%u PlannedSwapchainSamples=%u FutureResolveForGameMSAA=%s SwapchainCreate=NEXT BeginSession=NO FrameWait=NO PoseLocate=NO HeadsetTakeoverAvoided=YES HeadsetAgnostic=YES",
            kOpenXRBackendName,
            static_cast<int>(result),
            static_cast<unsigned int>(formatCount),
            static_cast<unsigned int>(writtenFormatCount),
            gOpenXRSelectedColorSwapchainFormatValid ? "YES" : "NO",
            static_cast<long long>(gOpenXRSelectedColorSwapchainFormat),
            DxgiFormatName(gOpenXRSelectedColorSwapchainFormat),
            bestRank,
            gGameSwapChainHDRLikely ? "HDR_GAME_PREFERS_FLOAT_OR_10BIT" : "SDR_GAME_PREFERS_SRGB",
            gGameSwapChainDescValid ? "YES" : "NO",
            static_cast<int>(gGameSwapChainFormat),
            DxgiFormatName(gGameSwapChainFormat),
            gGameSwapChainHDRLikely ? "YES" : "NO",
            gameMSAA ? "YES" : "NO",
            gGameSwapChainDescValid ? gGameSwapChainSampleDesc.Count : 0,
            gGameSwapChainDescValid ? gGameSwapChainSampleDesc.Quality : 0,
            gOpenXRPrimaryStereoViewConfigValid ? "YES" : "NO",
            static_cast<unsigned int>(gOpenXREyeRecommendedWidth),
            static_cast<unsigned int>(gOpenXREyeRecommendedHeight),
            static_cast<unsigned int>(gOpenXREyeRecommendedSamples),
            static_cast<unsigned int>(gOpenXREyeMaxSamples),
            static_cast<unsigned int>(gOpenXRPlannedSwapchainSamples),
            futureResolveForGameMSAA ? "YES" : "NO");

        for (std::uint32_t index = 0; index < writtenFormatCount; ++index)
        {
            KAI_Log("[OPENXR-SWAPCHAIN-FORMAT] Index=%u Format=%lld(%s) PreferredRank=%d",
                static_cast<unsigned int>(index),
                static_cast<long long>(formats[index]),
                DxgiFormatName(formats[index]),
                PreferredColorSwapchainFormatRank(formats[index]));
        }
    }

    void DestroyOpenXRColorSwapchains(const char* reason)
    {
        for (std::uint32_t eye = 0; eye < kOpenXRStereoEyeCount; ++eye)
        {
            for (std::uint32_t imageIndex = 0;
                imageIndex < kOpenXRSwapchainImageCapacity;
                ++imageIndex)
            {
                gOpenXRColorSwapchainImageTextures[eye][imageIndex] = nullptr;
            }
            gOpenXRColorSwapchainImageCounts[eye] = 0;

            if (gOpenXRColorSwapchains[eye] == XR_NULL_HANDLE)
                continue;

            XrSwapchain swapchain = gOpenXRColorSwapchains[eye];
            gOpenXRColorSwapchains[eye] = XR_NULL_HANDLE;

            const XrResult result = xrDestroySwapchain(swapchain);
            KAI_Log("[OPENXR-SWAPCHAIN] Shutdown Eye=%u Result=%d Success=%s Reason=%s SessionBegun=NO FrameWait=NO PoseLocate=NO",
                static_cast<unsigned int>(eye),
                static_cast<int>(result),
                XR_SUCCEEDED(result) ? "YES" : "NO",
                reason ? reason : "UNSPECIFIED");
        }

        gOpenXRColorSwapchainsReady = false;
    }

    void DestroyOpenXRBridgeResources(const char* reason)
    {
        const bool hadBridgeDevice = gOpenXRBridgeD3D11Device != nullptr;
        const bool hadBridgeContext = gOpenXRBridgeImmediateContext != nullptr;
        const bool hadBridgeResources =
            hadBridgeDevice ||
            hadBridgeContext ||
            gOpenXRBridgeEyeTextures[0] ||
            gOpenXRBridgeEyeTextures[1] ||
            gOpenXRBridgeReadbackTextures[0] ||
            gOpenXRBridgeReadbackTextures[1] ||
            gOpenXRBridgeEyeRTVs[0] ||
            gOpenXRBridgeEyeRTVs[1] ||
            gOpenXRBridgeEyeSRVs[0] ||
            gOpenXRBridgeEyeSRVs[1];
        const bool wasReady = gOpenXRBridgeResourcesReady;

        for (std::uint32_t eye = 0; eye < kOpenXRStereoEyeCount; ++eye)
        {
            if (gOpenXRBridgeEyeSRVs[eye])
            {
                gOpenXRBridgeEyeSRVs[eye]->Release();
                gOpenXRBridgeEyeSRVs[eye] = nullptr;
            }

            if (gOpenXRBridgeEyeRTVs[eye])
            {
                gOpenXRBridgeEyeRTVs[eye]->Release();
                gOpenXRBridgeEyeRTVs[eye] = nullptr;
            }

            if (gOpenXRBridgeEyeTextures[eye])
            {
                gOpenXRBridgeEyeTextures[eye]->Release();
                gOpenXRBridgeEyeTextures[eye] = nullptr;
            }

            if (gOpenXRBridgeReadbackTextures[eye])
            {
                gOpenXRBridgeReadbackTextures[eye]->Release();
                gOpenXRBridgeReadbackTextures[eye] = nullptr;
            }
        }

        gOpenXRBridgeResourcesReady = false;

        if (gOpenXRBridgeImmediateContext)
        {
            gOpenXRBridgeImmediateContext->Release();
            gOpenXRBridgeImmediateContext = nullptr;
        }

        if (gOpenXRBridgeD3D11Device)
        {
            gOpenXRBridgeD3D11Device->Release();
            gOpenXRBridgeD3D11Device = nullptr;
        }

        if (!hadBridgeResources)
            return;

        KAI_Log("[OPENXR-BRIDGE] Destroy=OK Reason=%s HadGameDeviceReference=%s HadImmediateContext=%s ResourcesWereReady=%s ResourcesReady=NO ClearCalls=%ld ClearFailures=%ld ReadbackAttempts=%ld ReadbackSuccesses=%ld ReadbackFailures=%ld SessionHeld=NO BeginSession=NO FrameWait=NO PoseLocate=NO",
            reason ? reason : "UNSPECIFIED",
            hadBridgeDevice ? "YES" : "NO",
            hadBridgeContext ? "YES" : "NO",
            wasReady ? "YES" : "NO",
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBridgeClearCalls, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBridgeClearFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBridgeReadbackAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBridgeReadbackSuccesses, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBridgeReadbackFailures, 0, 0)));
    }

    void CreateOpenXRBridgeResourcesIfReady(ID3D11Device* device)
    {
        if (gOpenXRBridgeResourcesReady)
            return;

        if (InterlockedCompareExchange(&gOpenXRBridgeCreateBusy, 1, 0) != 0)
            return;

        InterlockedIncrement(&gOpenXRBridgeCreateAttempts);

        const bool ready =
            device != nullptr &&
            gOpenXRPrimaryStereoViewConfigValid &&
            gOpenXRPrimaryStereoViewCount >= kOpenXRStereoEyeCount &&
            gOpenXRSelectedColorSwapchainFormatValid &&
            gOpenXREyeRecommendedWidth > 0 &&
            gOpenXREyeRecommendedHeight > 0 &&
            gOpenXRPlannedSwapchainSamples > 0;
        if (!ready)
        {
            InterlockedIncrement(&gOpenXRBridgeCreateFailures);
            KAI_Log("[OPENXR-BRIDGE] Create=SKIPPED Backend=%s Device=%p ViewConfigValid=%s ViewCount=%u SelectedFormatValid=%s EyeRecommended=%ux%u PlannedSamples=%u SessionHeld=NO BeginSession=NO FrameWait=NO PoseLocate=NO HeadsetAgnostic=YES",
                kOpenXRBackendName,
                device,
                gOpenXRPrimaryStereoViewConfigValid ? "YES" : "NO",
                static_cast<unsigned int>(gOpenXRPrimaryStereoViewCount),
                gOpenXRSelectedColorSwapchainFormatValid ? "YES" : "NO",
                static_cast<unsigned int>(gOpenXREyeRecommendedWidth),
                static_cast<unsigned int>(gOpenXREyeRecommendedHeight),
                static_cast<unsigned int>(gOpenXRPlannedSwapchainSamples));
            InterlockedExchange(&gOpenXRBridgeCreateBusy, 0);
            return;
        }

        const DXGI_FORMAT bridgeFormat =
            static_cast<DXGI_FORMAT>(gOpenXRSelectedColorSwapchainFormat);
        const UINT bridgeSamples =
            (std::max)(1u, static_cast<UINT>(gOpenXRPlannedSwapchainSamples));

        UINT formatSupport = 0;
        const HRESULT formatSupportResult =
            device->CheckFormatSupport(bridgeFormat, &formatSupport);

        UINT sampleQualityLevels = 0;
        const HRESULT sampleResult =
            device->CheckMultisampleQualityLevels(
                bridgeFormat,
                bridgeSamples,
                &sampleQualityLevels);

        D3D11_TEXTURE2D_DESC textureDesc{};
        textureDesc.Width = gOpenXREyeRecommendedWidth;
        textureDesc.Height = gOpenXREyeRecommendedHeight;
        textureDesc.MipLevels = 1;
        textureDesc.ArraySize = 1;
        textureDesc.Format = bridgeFormat;
        textureDesc.SampleDesc.Count = bridgeSamples;
        textureDesc.SampleDesc.Quality = 0;
        textureDesc.Usage = D3D11_USAGE_DEFAULT;
        textureDesc.BindFlags =
            D3D11_BIND_RENDER_TARGET |
            D3D11_BIND_SHADER_RESOURCE;

        D3D11_TEXTURE2D_DESC readbackDesc{};
        readbackDesc.Width = 1;
        readbackDesc.Height = 1;
        readbackDesc.MipLevels = 1;
        readbackDesc.ArraySize = 1;
        readbackDesc.Format = bridgeFormat;
        readbackDesc.SampleDesc.Count = 1;
        readbackDesc.SampleDesc.Quality = 0;
        readbackDesc.Usage = D3D11_USAGE_STAGING;
        readbackDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

        device->AddRef();
        gOpenXRBridgeD3D11Device = device;
        device->GetImmediateContext(&gOpenXRBridgeImmediateContext);

        bool allReady = true;
        if (!gOpenXRBridgeImmediateContext)
            allReady = false;

        for (std::uint32_t eye = 0; eye < kOpenXRStereoEyeCount; ++eye)
        {
            HRESULT textureResult =
                device->CreateTexture2D(
                    &textureDesc,
                    nullptr,
                    &gOpenXRBridgeEyeTextures[eye]);
            HRESULT readbackResult = E_PENDING;
            HRESULT rtvResult = E_POINTER;
            HRESULT srvResult = E_POINTER;

            if (SUCCEEDED(textureResult) && gOpenXRBridgeEyeTextures[eye])
            {
                if (textureDesc.SampleDesc.Count == 1)
                {
                    readbackResult =
                        device->CreateTexture2D(
                            &readbackDesc,
                            nullptr,
                            &gOpenXRBridgeReadbackTextures[eye]);
                }

                rtvResult =
                    device->CreateRenderTargetView(
                        gOpenXRBridgeEyeTextures[eye],
                        nullptr,
                        &gOpenXRBridgeEyeRTVs[eye]);
                srvResult =
                    device->CreateShaderResourceView(
                        gOpenXRBridgeEyeTextures[eye],
                        nullptr,
                        &gOpenXRBridgeEyeSRVs[eye]);
            }

            const bool eyeReady =
                SUCCEEDED(textureResult) &&
                SUCCEEDED(rtvResult) &&
                SUCCEEDED(srvResult) &&
                gOpenXRBridgeEyeTextures[eye] &&
                gOpenXRBridgeEyeRTVs[eye] &&
                gOpenXRBridgeEyeSRVs[eye];
            if (!eyeReady)
                allReady = false;

            KAI_Log("[OPENXR-BRIDGE] CreateEye=%s Backend=%s Eye=%u Texture=%p RTV=%p SRV=%p ReadbackTexture=%p TextureResult=0x%08lX RTVResult=0x%08lX SRVResult=0x%08lX ReadbackResult=0x%08lX ReadbackPolicy=%s Format=%d(%s) Size=%ux%u Samples=%u FormatSupportResult=0x%08lX FormatSupport=0x%08X RenderTargetSupported=%s ShaderSampleSupported=%s SampleResult=0x%08lX SampleQualityLevels=%u GameHDRLikely=%s GameMSAA=%s FutureResolveForGameMSAA=%s OpenXRSessionAlreadyTornDown=%s BeginSession=NO FrameWait=NO PoseLocate=NO Layers=0 HeadsetAgnostic=YES",
                eyeReady ? "OK" : "FAILED",
                kOpenXRBackendName,
                static_cast<unsigned int>(eye),
                gOpenXRBridgeEyeTextures[eye],
                gOpenXRBridgeEyeRTVs[eye],
                gOpenXRBridgeEyeSRVs[eye],
                gOpenXRBridgeReadbackTextures[eye],
                static_cast<unsigned long>(textureResult),
                static_cast<unsigned long>(rtvResult),
                static_cast<unsigned long>(srvResult),
                static_cast<unsigned long>(readbackResult),
                textureDesc.SampleDesc.Count == 1 ?
                    "ONE_PIXEL_STAGING_TEXTURE" :
                    "SKIPPED_MSAA_REQUIRES_RESOLVE",
                static_cast<int>(textureDesc.Format),
                DxgiFormatName(textureDesc.Format),
                static_cast<unsigned int>(textureDesc.Width),
                static_cast<unsigned int>(textureDesc.Height),
                static_cast<unsigned int>(textureDesc.SampleDesc.Count),
                static_cast<unsigned long>(formatSupportResult),
                static_cast<unsigned int>(formatSupport),
                (formatSupport & D3D11_FORMAT_SUPPORT_RENDER_TARGET) ? "YES" : "NO",
                (formatSupport & D3D11_FORMAT_SUPPORT_SHADER_SAMPLE) ? "YES" : "NO",
                static_cast<unsigned long>(sampleResult),
                static_cast<unsigned int>(sampleQualityLevels),
                gGameSwapChainHDRLikely ? "YES" : "NO",
                gGameSwapChainDescValid && gGameSwapChainSampleDesc.Count > 1 ? "YES" : "NO",
                gGameSwapChainDescValid &&
                    gGameSwapChainSampleDesc.Count > 1 &&
                    gOpenXRPlannedSwapchainSamples < gGameSwapChainSampleDesc.Count ? "YES" : "NO",
                gOpenXRSession == XR_NULL_HANDLE ? "YES" : "NO");
        }

        gOpenXRBridgeResourcesReady =
            allReady &&
            gOpenXRBridgeImmediateContext &&
            gOpenXRBridgeEyeTextures[0] &&
            gOpenXRBridgeEyeTextures[1] &&
            gOpenXRBridgeEyeRTVs[0] &&
            gOpenXRBridgeEyeRTVs[1] &&
            gOpenXRBridgeEyeSRVs[0] &&
            gOpenXRBridgeEyeSRVs[1];
        if (gOpenXRBridgeResourcesReady)
            gOpenXRBridgeResourcesEverReady = true;
        else
            InterlockedIncrement(&gOpenXRBridgeCreateFailures);

        KAI_Log("[OPENXR-BRIDGE] MonoRuntimeEyeBridgeReady=%s ImmediateContext=%p LeftTexture=%p LeftRTV=%p LeftSRV=%p LeftReadback=%p RightTexture=%p RightRTV=%p RightSRV=%p RightReadback=%p Format=%d(%s) Size=%ux%u Samples=%u Source=GAME_D3D11_DEVICE Target=FUTURE_OPENXR_SWAPCHAIN_COPY_OR_RENDER NextStep=OFFSCREEN_CLEAR_PLUS_PIXEL_READBACK_ON_PRESENT SessionHeld=NO BeginSession=NO FrameWait=NO PoseLocate=NO Layers=0 HeadsetTakeoverAvoided=YES HeadsetAgnostic=YES",
            gOpenXRBridgeResourcesReady ? "YES" : "NO",
            gOpenXRBridgeImmediateContext,
            gOpenXRBridgeEyeTextures[0],
            gOpenXRBridgeEyeRTVs[0],
            gOpenXRBridgeEyeSRVs[0],
            gOpenXRBridgeReadbackTextures[0],
            gOpenXRBridgeEyeTextures[1],
            gOpenXRBridgeEyeRTVs[1],
            gOpenXRBridgeEyeSRVs[1],
            gOpenXRBridgeReadbackTextures[1],
            static_cast<int>(textureDesc.Format),
            DxgiFormatName(textureDesc.Format),
            static_cast<unsigned int>(textureDesc.Width),
            static_cast<unsigned int>(textureDesc.Height),
            static_cast<unsigned int>(textureDesc.SampleDesc.Count));

        if (!gOpenXRBridgeResourcesReady)
            DestroyOpenXRBridgeResources("CREATE_FAILED_PARTIAL");

        InterlockedExchange(&gOpenXRBridgeCreateBusy, 0);
    }

    void CreateOpenXRColorSwapchainsIfReady(XrSession session)
    {
        if (gOpenXRColorSwapchainsReady)
            return;

        const bool ready =
            session != XR_NULL_HANDLE &&
            gOpenXRPrimaryStereoViewConfigValid &&
            gOpenXRPrimaryStereoViewCount >= kOpenXRStereoEyeCount &&
            gOpenXRSelectedColorSwapchainFormatValid &&
            gOpenXREyeRecommendedWidth > 0 &&
            gOpenXREyeRecommendedHeight > 0 &&
            gOpenXRPlannedSwapchainSamples > 0;
        if (!ready)
        {
            KAI_Log("[OPENXR-SWAPCHAIN] Create=SKIPPED Backend=%s Session=%p ViewConfigValid=%s ViewCount=%u SelectedFormatValid=%s EyeRecommended=%ux%u PlannedSamples=%u BeginSession=NO FrameWait=NO PoseLocate=NO HeadsetAgnostic=YES",
                kOpenXRBackendName,
                session,
                gOpenXRPrimaryStereoViewConfigValid ? "YES" : "NO",
                static_cast<unsigned int>(gOpenXRPrimaryStereoViewCount),
                gOpenXRSelectedColorSwapchainFormatValid ? "YES" : "NO",
                static_cast<unsigned int>(gOpenXREyeRecommendedWidth),
                static_cast<unsigned int>(gOpenXREyeRecommendedHeight),
                static_cast<unsigned int>(gOpenXRPlannedSwapchainSamples));
            return;
        }

        InterlockedIncrement(&gOpenXRSwapchainCreateAttempts);

        bool allCreated = true;
        for (std::uint32_t eye = 0; eye < kOpenXRStereoEyeCount; ++eye)
        {
            if (gOpenXRColorSwapchains[eye] != XR_NULL_HANDLE)
                continue;

            XrSwapchainCreateInfo createInfo{ XR_TYPE_SWAPCHAIN_CREATE_INFO };
            createInfo.usageFlags =
                XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT |
                XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
            createInfo.format = gOpenXRSelectedColorSwapchainFormat;
            createInfo.sampleCount = gOpenXRPlannedSwapchainSamples;
            createInfo.width = gOpenXREyeRecommendedWidth;
            createInfo.height = gOpenXREyeRecommendedHeight;
            createInfo.faceCount = 1;
            createInfo.arraySize = 1;
            createInfo.mipCount = 1;

            XrSwapchain swapchain = XR_NULL_HANDLE;
            XrResult result =
                xrCreateSwapchain(session, &createInfo, &swapchain);
            if (XR_FAILED(result) || swapchain == XR_NULL_HANDLE)
            {
                InterlockedIncrement(&gOpenXRSwapchainCreateFailures);
                allCreated = false;
                KAI_Log("[OPENXR-SWAPCHAIN] Create=FAILED Backend=%s Eye=%u Result=%d Format=%lld(%s) Size=%ux%u Samples=%u Usage=COLOR_ATTACHMENT|SAMPLED BeginSession=NO FrameWait=NO PoseLocate=NO HeadsetAgnostic=YES",
                    kOpenXRBackendName,
                    static_cast<unsigned int>(eye),
                    static_cast<int>(result),
                    static_cast<long long>(createInfo.format),
                    DxgiFormatName(createInfo.format),
                    static_cast<unsigned int>(createInfo.width),
                    static_cast<unsigned int>(createInfo.height),
                    static_cast<unsigned int>(createInfo.sampleCount));
                continue;
            }

            gOpenXRColorSwapchains[eye] = swapchain;

            std::uint32_t imageCount = 0;
            result =
                xrEnumerateSwapchainImages(
                    swapchain,
                    0,
                    &imageCount,
                    nullptr);

            XrSwapchainImageD3D11KHR images[kOpenXRSwapchainImageCapacity]{};
            for (std::uint32_t imageIndex = 0;
                imageIndex < kOpenXRSwapchainImageCapacity;
                ++imageIndex)
            {
                images[imageIndex].type = XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR;
            }

            std::uint32_t writtenImageCount = 0;
            if (XR_SUCCEEDED(result) && imageCount > 0)
            {
                result =
                    xrEnumerateSwapchainImages(
                        swapchain,
                        (std::min)(imageCount, kOpenXRSwapchainImageCapacity),
                        &writtenImageCount,
                        reinterpret_cast<XrSwapchainImageBaseHeader*>(images));
            }

            InterlockedIncrement(&gOpenXRSwapchainImageEnumerations);
            if (XR_FAILED(result))
            {
                InterlockedIncrement(&gOpenXRSwapchainImageFailures);
                allCreated = false;
            }
            gOpenXRColorSwapchainImageCounts[eye] = writtenImageCount;

            KAI_Log("[OPENXR-SWAPCHAIN] Create=OK Backend=%s Eye=%u Swapchain=%p Format=%lld(%s) Size=%ux%u Samples=%u Usage=COLOR_ATTACHMENT|SAMPLED ImageEnumerateResult=%d ImageCount=%u WrittenImageCount=%u BeginSession=NO FrameWait=NO PoseLocate=NO Layers=0 HeadsetTakeoverAvoided=YES HeadsetAgnostic=YES",
                kOpenXRBackendName,
                static_cast<unsigned int>(eye),
                swapchain,
                static_cast<long long>(createInfo.format),
                DxgiFormatName(createInfo.format),
                static_cast<unsigned int>(createInfo.width),
                static_cast<unsigned int>(createInfo.height),
                static_cast<unsigned int>(createInfo.sampleCount),
                static_cast<int>(result),
                static_cast<unsigned int>(imageCount),
                static_cast<unsigned int>(writtenImageCount));

            for (std::uint32_t imageIndex = 0;
                imageIndex < writtenImageCount;
                ++imageIndex)
            {
                if (imageIndex < kOpenXRSwapchainImageCapacity)
                {
                    gOpenXRColorSwapchainImageTextures[eye][imageIndex] =
                        images[imageIndex].texture;
                }

                KAI_Log("[OPENXR-SWAPCHAIN-IMAGE] Eye=%u Index=%u Texture=%p Format=%lld(%s) Size=%ux%u Samples=%u BeginSession=NO FrameWait=NO PoseLocate=NO",
                    static_cast<unsigned int>(eye),
                    static_cast<unsigned int>(imageIndex),
                    images[imageIndex].texture,
                    static_cast<long long>(createInfo.format),
                    DxgiFormatName(createInfo.format),
                    static_cast<unsigned int>(createInfo.width),
                    static_cast<unsigned int>(createInfo.height),
                    static_cast<unsigned int>(createInfo.sampleCount));
            }
        }

        gOpenXRColorSwapchainsReady =
            allCreated &&
            gOpenXRColorSwapchains[0] != XR_NULL_HANDLE &&
            gOpenXRColorSwapchains[1] != XR_NULL_HANDLE &&
            gOpenXRColorSwapchainImageCounts[0] > 0 &&
            gOpenXRColorSwapchainImageCounts[1] > 0;
        if (gOpenXRColorSwapchainsReady)
            gOpenXRColorSwapchainsEverReady = true;

        KAI_Log("[OPENXR-SWAPCHAIN] MonoRuntimeEyeSwapchainsReady=%s LeftSwapchain=%p LeftImages=%u RightSwapchain=%p RightImages=%u BeginSession=NO FrameWait=NO PoseLocate=NO Layers=0 NextStep=RENDER_TARGET_BRIDGE_OR_LAYER_SUBMISSION_POLICY HeadsetTakeoverAvoided=YES HeadsetAgnostic=YES",
            gOpenXRColorSwapchainsReady ? "YES" : "NO",
            gOpenXRColorSwapchains[0],
            static_cast<unsigned int>(gOpenXRColorSwapchainImageCounts[0]),
            gOpenXRColorSwapchains[1],
            static_cast<unsigned int>(gOpenXRColorSwapchainImageCounts[1]));
    }

    void ProbeOpenXRSwapchainAcquireReleaseIfReady()
    {
        const bool ready =
            gOpenXRSession != XR_NULL_HANDLE &&
            gOpenXRColorSwapchainsReady &&
            gOpenXRColorSwapchains[0] != XR_NULL_HANDLE &&
            gOpenXRColorSwapchains[1] != XR_NULL_HANDLE &&
            gGameD3D11DeviceForOpenXRSession != nullptr;
        if (!ready)
        {
            KAI_Log("[OPENXR-SWAPCHAIN-LIFECYCLE] Probe=SKIPPED Session=%p SwapchainsReady=%s LeftSwapchain=%p RightSwapchain=%p GameD3D11Device=%p BeginSession=NO FrameWait=NO PoseLocate=NO Layers=0 HeadsetAgnostic=YES",
                gOpenXRSession,
                gOpenXRColorSwapchainsReady ? "YES" : "NO",
                gOpenXRColorSwapchains[0],
                gOpenXRColorSwapchains[1],
                gGameD3D11DeviceForOpenXRSession);
            return;
        }

        InterlockedIncrement(&gOpenXRSwapchainAcquireReleaseProbeAttempts);
        InterlockedIncrement(&gOpenXRSwapchainImageWriteProbeAttempts);
        if (gOpenXRPlannedSwapchainSamples == 1)
        {
            InterlockedIncrement(
                &gOpenXRSwapchainImageReadbackProbeAttempts);
        }

        ID3D11DeviceContext* immediateContext = nullptr;
        gGameD3D11DeviceForOpenXRSession->GetImmediateContext(
            &immediateContext);

        bool allOk = true;
        bool allImageWritesOk = immediateContext != nullptr;
        bool allImageReadbacksOk =
            gOpenXRPlannedSwapchainSamples != 1 ||
            immediateContext != nullptr;
        std::uint8_t pixelBytes[kOpenXRStereoEyeCount][4]{};
        HRESULT rtvResults[kOpenXRStereoEyeCount]{ E_FAIL, E_FAIL };
        HRESULT readbackTextureResults[kOpenXRStereoEyeCount]{ E_FAIL, E_FAIL };
        HRESULT mapResults[kOpenXRStereoEyeCount]{ E_FAIL, E_FAIL };

        for (std::uint32_t eye = 0; eye < kOpenXRStereoEyeCount; ++eye)
        {
            XrSwapchainImageAcquireInfo acquireInfo{
                XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO
            };
            std::uint32_t imageIndex = 0xFFFFFFFFu;
            const XrResult acquireResult =
                xrAcquireSwapchainImage(
                    gOpenXRColorSwapchains[eye],
                    &acquireInfo,
                    &imageIndex);

            XrResult waitResult = XR_ERROR_VALIDATION_FAILURE;
            XrResult releaseResult = XR_ERROR_VALIDATION_FAILURE;
            ID3D11Texture2D* acquiredTexture = nullptr;
            ID3D11Device* acquiredTextureDevice = nullptr;
            ID3D11DeviceContext* acquiredTextureContext = nullptr;
            ID3D11RenderTargetView* acquiredRTV = nullptr;
            ID3D11Texture2D* readbackTexture = nullptr;
            bool imageWriteOk = false;
            bool imageReadbackOk = gOpenXRPlannedSwapchainSamples != 1;
            bool textureDescValid = false;
            D3D11_TEXTURE2D_DESC textureDesc{};
            DXGI_FORMAT primaryRTVFormat = DXGI_FORMAT_UNKNOWN;
            DXGI_FORMAT fallbackRTVFormat = DXGI_FORMAT_UNKNOWN;
            DXGI_FORMAT finalRTVFormat = DXGI_FORMAT_UNKNOWN;
            DXGI_FORMAT stagingFormat = DXGI_FORMAT_UNKNOWN;
            HRESULT fallbackRTVResult = E_FAIL;

            if (XR_SUCCEEDED(acquireResult))
            {
                XrSwapchainImageWaitInfo waitInfo{
                    XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO
                };
                waitInfo.timeout = kOpenXRSwapchainImageWaitTimeoutNs;
                waitResult =
                    xrWaitSwapchainImage(
                        gOpenXRColorSwapchains[eye],
                        &waitInfo);
                if (waitResult == XR_TIMEOUT_EXPIRED)
                    InterlockedIncrement(
                        &gOpenXRSwapchainAcquireReleaseProbeTimeouts);

                if (XR_SUCCEEDED(waitResult) &&
                    imageIndex < gOpenXRColorSwapchainImageCounts[eye] &&
                    imageIndex < kOpenXRSwapchainImageCapacity)
                {
                    acquiredTexture =
                        gOpenXRColorSwapchainImageTextures[eye][imageIndex];
                }

                if (acquiredTexture)
                {
                    acquiredTexture->GetDesc(&textureDesc);
                    textureDescValid = true;
                    acquiredTexture->GetDevice(&acquiredTextureDevice);
                    if (acquiredTextureDevice)
                    {
                        acquiredTextureDevice->GetImmediateContext(
                            &acquiredTextureContext);
                    }
                }

                ID3D11Device* renderDevice =
                    acquiredTextureDevice ?
                        acquiredTextureDevice :
                        gGameD3D11DeviceForOpenXRSession;
                ID3D11DeviceContext* renderContext =
                    acquiredTextureContext ?
                        acquiredTextureContext :
                        immediateContext;

                if (renderContext && renderDevice && acquiredTexture)
                {
                    ResolveTypedColorViewFormats(
                        textureDescValid ?
                            textureDesc.Format :
                            DXGI_FORMAT_UNKNOWN,
                        static_cast<DXGI_FORMAT>(
                            gOpenXRSelectedColorSwapchainFormat),
                        &primaryRTVFormat,
                        &fallbackRTVFormat);

                    D3D11_RENDER_TARGET_VIEW_DESC rtvDesc{};
                    rtvDesc.Format = primaryRTVFormat;
                    if (textureDescValid && textureDesc.SampleDesc.Count > 1)
                    {
                        rtvDesc.ViewDimension =
                            D3D11_RTV_DIMENSION_TEXTURE2DMS;
                    }
                    else
                    {
                        rtvDesc.ViewDimension =
                            D3D11_RTV_DIMENSION_TEXTURE2D;
                        rtvDesc.Texture2D.MipSlice = 0;
                    }

                    rtvResults[eye] =
                        renderDevice->CreateRenderTargetView(
                            acquiredTexture,
                            &rtvDesc,
                            &acquiredRTV);
                    finalRTVFormat = rtvDesc.Format;
                    if (FAILED(rtvResults[eye]) &&
                        fallbackRTVFormat != DXGI_FORMAT_UNKNOWN)
                    {
                        rtvDesc.Format = fallbackRTVFormat;
                        fallbackRTVResult =
                            renderDevice->CreateRenderTargetView(
                                acquiredTexture,
                                &rtvDesc,
                                &acquiredRTV);
                        if (SUCCEEDED(fallbackRTVResult))
                        {
                            rtvResults[eye] = fallbackRTVResult;
                            finalRTVFormat = fallbackRTVFormat;
                        }
                    }

                    if (SUCCEEDED(rtvResults[eye]) && acquiredRTV)
                    {
                        const float clearColor[4]{
                            eye == 0 ? 0.20f : 0.01f,
                            eye == 0 ? 0.02f : 0.06f,
                            eye == 0 ? 0.02f : 0.20f,
                            1.0f
                        };
                        renderContext->ClearRenderTargetView(
                            acquiredRTV,
                            clearColor);
                        imageWriteOk = true;
                    }

                    if (imageWriteOk &&
                        gOpenXRPlannedSwapchainSamples == 1)
                    {
                        D3D11_TEXTURE2D_DESC stagingDesc{};
                        stagingDesc.Width = 1;
                        stagingDesc.Height = 1;
                        stagingDesc.MipLevels = 1;
                        stagingDesc.ArraySize = 1;
                        stagingDesc.Format =
                            textureDescValid ?
                                textureDesc.Format :
                                finalRTVFormat;
                        stagingFormat = stagingDesc.Format;
                        stagingDesc.SampleDesc.Count = 1;
                        stagingDesc.SampleDesc.Quality = 0;
                        stagingDesc.Usage = D3D11_USAGE_STAGING;
                        stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

                        readbackTextureResults[eye] =
                            renderDevice->CreateTexture2D(
                                &stagingDesc,
                                nullptr,
                                &readbackTexture);
                        if (SUCCEEDED(readbackTextureResults[eye]) &&
                            readbackTexture)
                        {
                            D3D11_BOX sourceBox{};
                            sourceBox.left = 0;
                            sourceBox.top = 0;
                            sourceBox.front = 0;
                            sourceBox.right = 1;
                            sourceBox.bottom = 1;
                            sourceBox.back = 1;

                            renderContext->CopySubresourceRegion(
                                readbackTexture,
                                0,
                                0,
                                0,
                                0,
                                acquiredTexture,
                                0,
                                &sourceBox);

                            D3D11_MAPPED_SUBRESOURCE mapped{};
                            mapResults[eye] =
                                renderContext->Map(
                                    readbackTexture,
                                    0,
                                    D3D11_MAP_READ,
                                    0,
                                    &mapped);
                            if (SUCCEEDED(mapResults[eye]) && mapped.pData)
                            {
                                const std::uint8_t* pixel =
                                    static_cast<const std::uint8_t*>(
                                        mapped.pData);
                                pixelBytes[eye][0] = pixel[0];
                                pixelBytes[eye][1] = pixel[1];
                                pixelBytes[eye][2] = pixel[2];
                                pixelBytes[eye][3] = pixel[3];
                                renderContext->Unmap(readbackTexture, 0);
                                imageReadbackOk = true;
                            }
                            else
                            {
                                imageReadbackOk = false;
                            }
                        }
                        else
                        {
                            imageReadbackOk = false;
                        }
                    }
                    else if (gOpenXRPlannedSwapchainSamples != 1)
                    {
                        imageReadbackOk = true;
                    }
                }
                else
                {
                    imageReadbackOk = false;
                }

                XrSwapchainImageReleaseInfo releaseInfo{
                    XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO
                };
                releaseResult =
                    xrReleaseSwapchainImage(
                        gOpenXRColorSwapchains[eye],
                        &releaseInfo);
            }

            if (acquiredRTV)
                acquiredRTV->Release();
            if (readbackTexture)
                readbackTexture->Release();
            if (acquiredTextureContext)
                acquiredTextureContext->Release();
            if (acquiredTextureDevice)
                acquiredTextureDevice->Release();

            const bool eyeOk =
                XR_SUCCEEDED(acquireResult) &&
                XR_SUCCEEDED(waitResult) &&
                XR_SUCCEEDED(releaseResult);
            if (!eyeOk)
                allOk = false;
            if (!imageWriteOk)
                allImageWritesOk = false;
            if (!imageReadbackOk)
                allImageReadbacksOk = false;

            KAI_Log("[OPENXR-SWAPCHAIN-LIFECYCLE] ProbeEye=%s Eye=%u Swapchain=%p AcquireResult=%d WaitResult=%d ReleaseResult=%d ImageIndex=%u WaitTimeoutNs=%lld SessionBegun=NO FrameWait=NO FrameBegin=NO FrameEnd=NO PoseLocate=NO Layers=0 ImageWrite=%s HeadsetTakeoverAvoided=YES HeadsetAgnostic=YES",
                eyeOk ? "OK" : "FAILED",
                static_cast<unsigned int>(eye),
                gOpenXRColorSwapchains[eye],
                static_cast<int>(acquireResult),
                static_cast<int>(waitResult),
                static_cast<int>(releaseResult),
                static_cast<unsigned int>(imageIndex),
                static_cast<long long>(kOpenXRSwapchainImageWaitTimeoutNs),
                imageWriteOk ? "YES" : "NO");

            KAI_Log("[OPENXR-SWAPCHAIN-IMAGE-WRITE] ProbeEye=%s Eye=%u Swapchain=%p ImageIndex=%u RuntimeTexture=%p RuntimeTextureDevice=%p GameDevice=%p DeviceMatchesGame=%s ImmediateContext=%p RuntimeTextureContext=%p RTV=%p PrimaryRTVResult=0x%08lX FallbackRTVResult=0x%08lX RTVDesc=TYPED_VIEW_OVER_RUNTIME_RESOURCE PrimaryRTVFormat=%d(%s) FallbackRTVFormat=%d(%s) FinalRTVFormat=%d(%s) TextureDescValid=%s TextureFormat=%d(%s) TextureTypeless=%s TextureSize=%ux%u TextureMipLevels=%u TextureArray=%u TextureSamples=%u TextureQuality=%u TextureUsage=%u TextureBindFlags=0x%08X TextureCPUAccess=0x%08X TextureMisc=0x%08X ClearColor=%s PlannedFormat=%lld(%s) PlannedSize=%ux%u PlannedSamples=%u SessionBegun=NO FrameWait=NO FrameBegin=NO FrameEnd=NO PoseLocate=NO Layers=0 WritesGameBackBuffer=NO HeadsetTakeoverAvoided=YES HeadsetAgnostic=YES",
                imageWriteOk ? "OK" : "FAILED",
                static_cast<unsigned int>(eye),
                gOpenXRColorSwapchains[eye],
                static_cast<unsigned int>(imageIndex),
                acquiredTexture,
                acquiredTextureDevice,
                gGameD3D11DeviceForOpenXRSession,
                acquiredTextureDevice == gGameD3D11DeviceForOpenXRSession ?
                    "YES" :
                    "NO",
                immediateContext,
                acquiredTextureContext,
                acquiredRTV,
                static_cast<unsigned long>(rtvResults[eye]),
                static_cast<unsigned long>(fallbackRTVResult),
                static_cast<int>(primaryRTVFormat),
                DxgiFormatName(primaryRTVFormat),
                static_cast<int>(fallbackRTVFormat),
                DxgiFormatName(fallbackRTVFormat),
                static_cast<int>(finalRTVFormat),
                DxgiFormatName(finalRTVFormat),
                textureDescValid ? "YES" : "NO",
                static_cast<int>(textureDesc.Format),
                textureDescValid ?
                    DxgiFormatName(textureDesc.Format) :
                    "UNKNOWN",
                textureDescValid &&
                    textureDesc.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS ?
                        "YES" :
                        "NO",
                textureDescValid ?
                    static_cast<unsigned int>(textureDesc.Width) :
                    0u,
                textureDescValid ?
                    static_cast<unsigned int>(textureDesc.Height) :
                    0u,
                textureDescValid ?
                    static_cast<unsigned int>(textureDesc.MipLevels) :
                    0u,
                textureDescValid ?
                    static_cast<unsigned int>(textureDesc.ArraySize) :
                    0u,
                textureDescValid ?
                    static_cast<unsigned int>(textureDesc.SampleDesc.Count) :
                    0u,
                textureDescValid ?
                    static_cast<unsigned int>(textureDesc.SampleDesc.Quality) :
                    0u,
                textureDescValid ?
                    static_cast<unsigned int>(textureDesc.Usage) :
                    0u,
                textureDescValid ?
                    static_cast<unsigned int>(textureDesc.BindFlags) :
                    0u,
                textureDescValid ?
                    static_cast<unsigned int>(textureDesc.CPUAccessFlags) :
                    0u,
                textureDescValid ?
                    static_cast<unsigned int>(textureDesc.MiscFlags) :
                    0u,
                eye == 0 ? "LEFT_RUNTIME_DIM_RED" : "RIGHT_RUNTIME_DIM_BLUE",
                static_cast<long long>(gOpenXRSelectedColorSwapchainFormat),
                DxgiFormatName(gOpenXRSelectedColorSwapchainFormat),
                static_cast<unsigned int>(gOpenXREyeRecommendedWidth),
                static_cast<unsigned int>(gOpenXREyeRecommendedHeight),
                static_cast<unsigned int>(gOpenXRPlannedSwapchainSamples));

            KAI_Log("[OPENXR-SWAPCHAIN-IMAGE-READBACK] ProbeEye=%s Eye=%u ImageIndex=%u RuntimeTexture=%p StagingResult=0x%08lX MapResult=0x%08lX StagingFormat=%d(%s) FinalRTVFormat=%d(%s) RGBA8=(%u,%u,%u,%u) ReadbackPolicy=%s Source=RUNTIME_SWAPCHAIN_IMAGE_CLEAR BeginSession=NO FrameWait=NO FrameBegin=NO FrameEnd=NO PoseLocate=NO Layers=0 HeadsetTakeoverAvoided=YES HeadsetAgnostic=YES",
                imageReadbackOk ? "OK" : "FAILED",
                static_cast<unsigned int>(eye),
                static_cast<unsigned int>(imageIndex),
                acquiredTexture,
                static_cast<unsigned long>(readbackTextureResults[eye]),
                static_cast<unsigned long>(mapResults[eye]),
                static_cast<int>(stagingFormat),
                DxgiFormatName(stagingFormat),
                static_cast<int>(finalRTVFormat),
                DxgiFormatName(finalRTVFormat),
                static_cast<unsigned int>(pixelBytes[eye][0]),
                static_cast<unsigned int>(pixelBytes[eye][1]),
                static_cast<unsigned int>(pixelBytes[eye][2]),
                static_cast<unsigned int>(pixelBytes[eye][3]),
                gOpenXRPlannedSwapchainSamples == 1 ?
                    "ONE_PIXEL_STAGING_TEXTURE" :
                    "SKIPPED_MSAA_REQUIRES_RESOLVE");
        }

        if (allOk)
            InterlockedIncrement(
                &gOpenXRSwapchainAcquireReleaseProbeSuccesses);
        else
            InterlockedIncrement(
                &gOpenXRSwapchainAcquireReleaseProbeFailures);

        if (allImageWritesOk)
            InterlockedIncrement(&gOpenXRSwapchainImageWriteProbeSuccesses);
        else
            InterlockedIncrement(&gOpenXRSwapchainImageWriteProbeFailures);

        if (gOpenXRPlannedSwapchainSamples == 1)
        {
            if (allImageReadbacksOk)
            {
                InterlockedIncrement(
                    &gOpenXRSwapchainImageReadbackProbeSuccesses);
            }
            else
            {
                InterlockedIncrement(
                    &gOpenXRSwapchainImageReadbackProbeFailures);
            }
        }

        if (immediateContext)
            immediateContext->Release();

        KAI_Log("[OPENXR-SWAPCHAIN-LIFECYCLE] ProbeComplete=%s Attempts=%ld Successes=%ld Failures=%ld Timeouts=%ld ImageWriteSuccesses=%ld ImageWriteFailures=%ld ImageReadbackSuccesses=%ld ImageReadbackFailures=%ld Session=%p SwapchainsReady=%s BeginSession=NO FrameWait=NO PoseLocate=NO Layers=0 NextStep=BEGIN_SESSION_WITH_NO_LAYER_OR_FRAME_LOOP_HELD_SESSION_POLICY HeadsetTakeoverAvoided=YES HeadsetAgnostic=YES",
            allOk ? "OK" : "FAILED",
            static_cast<long>(
                InterlockedCompareExchange(
                    &gOpenXRSwapchainAcquireReleaseProbeAttempts,
                    0,
                    0)),
            static_cast<long>(
                InterlockedCompareExchange(
                    &gOpenXRSwapchainAcquireReleaseProbeSuccesses,
                    0,
                    0)),
            static_cast<long>(
                InterlockedCompareExchange(
                    &gOpenXRSwapchainAcquireReleaseProbeFailures,
                    0,
                    0)),
            static_cast<long>(
                InterlockedCompareExchange(
                    &gOpenXRSwapchainAcquireReleaseProbeTimeouts,
                    0,
                    0)),
            static_cast<long>(
                InterlockedCompareExchange(
                    &gOpenXRSwapchainImageWriteProbeSuccesses,
                    0,
                    0)),
            static_cast<long>(
                InterlockedCompareExchange(
                    &gOpenXRSwapchainImageWriteProbeFailures,
                    0,
                    0)),
            static_cast<long>(
                InterlockedCompareExchange(
                    &gOpenXRSwapchainImageReadbackProbeSuccesses,
                    0,
                    0)),
            static_cast<long>(
                InterlockedCompareExchange(
                    &gOpenXRSwapchainImageReadbackProbeFailures,
                    0,
                    0)),
            gOpenXRSession,
            gOpenXRColorSwapchainsReady ? "YES" : "NO");
    }

    void DestroyOpenXRSessionResources(const char* reason)
    {
        EndOpenXRSessionIfBegun(reason);
        DestroyOpenXRColorSwapchains(reason);

        if (gOpenXRStageSpace != XR_NULL_HANDLE)
        {
            XrSpace space = gOpenXRStageSpace;
            gOpenXRStageSpace = XR_NULL_HANDLE;
            const XrResult result = xrDestroySpace(space);
            KAI_Log("[OPENXR-REFERENCE-SPACE] Destroy Type=STAGE Result=%d Success=%s Reason=%s",
                static_cast<int>(result),
                XR_SUCCEEDED(result) ? "YES" : "NO",
                reason ? reason : "UNSPECIFIED");
        }

        if (gOpenXRLocalSpace != XR_NULL_HANDLE)
        {
            XrSpace space = gOpenXRLocalSpace;
            gOpenXRLocalSpace = XR_NULL_HANDLE;
            const XrResult result = xrDestroySpace(space);
            KAI_Log("[OPENXR-REFERENCE-SPACE] Destroy Type=LOCAL Result=%d Success=%s Reason=%s",
                static_cast<int>(result),
                XR_SUCCEEDED(result) ? "YES" : "NO",
                reason ? reason : "UNSPECIFIED");
        }

        if (gOpenXRSession != XR_NULL_HANDLE)
        {
            XrSession session = gOpenXRSession;
            gOpenXRSession = XR_NULL_HANDLE;
            const XrResult result = xrDestroySession(session);
            KAI_Log("[OPENXR-SESSION] Destroy Result=%d Success=%s Reason=%s SessionBegun=NO FrameWaits=%ld FrameBegins=%ld FrameEnds=%ld PoseLocate=NO HeadsetTakeoverAvoided=YES",
                static_cast<int>(result),
                XR_SUCCEEDED(result) ? "YES" : "NO",
                reason ? reason : "UNSPECIFIED",
                static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameWaits, 0, 0)),
                static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameBegins, 0, 0)),
                static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameEnds, 0, 0)));
        }

        InterlockedExchange(&gOpenXRSessionBegun, 0);
        gOpenXRSessionState = XR_SESSION_STATE_UNKNOWN;

        if (gGameD3D11DeviceForOpenXRSession)
        {
            gGameD3D11DeviceForOpenXRSession->Release();
            gGameD3D11DeviceForOpenXRSession = nullptr;
            KAI_Log("[OPENXR-SESSION] GameD3D11DeviceReference=RELEASED Reason=%s",
                reason ? reason : "UNSPECIFIED");
        }
    }

    void TryCreateOpenXRSessionFromGameD3D11Device(
        ID3D11Device* device,
        const DXGI_ADAPTER_DESC& adapterDesc,
        D3D_FEATURE_LEVEL gameFeatureLevel)
    {
        if (!device || gOpenXRSession != XR_NULL_HANDLE)
            return;

        if (InterlockedCompareExchange(
            &gOpenXRDiagnosticSessionProbeCompleted,
            0,
            0) != 0)
        {
            return;
        }

        if (InterlockedCompareExchange(&gOpenXRSessionCreateBusy, 1, 0) != 0)
            return;

        InterlockedIncrement(&gOpenXRSessionCreateAttempts);

        const bool openXRReady =
            gOpenXRInstance != XR_NULL_HANDLE &&
            gOpenXRSystemId != XR_NULL_SYSTEM_ID &&
            gOpenXRD3D11RequirementsValid;
        const bool adapterMatches =
            openXRReady &&
            SameLuid(adapterDesc.AdapterLuid, gOpenXRD3D11RequiredAdapterLuid);
        const bool featureLevelOk =
            openXRReady &&
            gameFeatureLevel >= gOpenXRD3D11RequiredMinFeatureLevel;
        if (!openXRReady || !adapterMatches || !featureLevelOk)
        {
            KAI_Log("[OPENXR-SESSION] Create=SKIPPED Backend=%s OpenXRReady=%s AdapterMatchesOpenXR=%s FeatureLevelMeetsOpenXR=%s PoseSession=NOT_STARTED FallbackToStub=YES HeadsetAgnostic=YES",
                kOpenXRBackendName,
                openXRReady ? "YES" : "NO",
                adapterMatches ? "YES" : "NO",
                featureLevelOk ? "YES" : "NO");
            InterlockedExchange(&gOpenXRSessionCreateBusy, 0);
            return;
        }

        if (!gGameD3D11DeviceForOpenXRSession)
        {
            device->AddRef();
            gGameD3D11DeviceForOpenXRSession = device;
        }

        XrGraphicsBindingD3D11KHR graphicsBinding{
            XR_TYPE_GRAPHICS_BINDING_D3D11_KHR
        };
        graphicsBinding.device = gGameD3D11DeviceForOpenXRSession;

        XrSessionCreateInfo sessionCreateInfo{ XR_TYPE_SESSION_CREATE_INFO };
        sessionCreateInfo.next = &graphicsBinding;
        sessionCreateInfo.systemId = gOpenXRSystemId;

        XrSession session = XR_NULL_HANDLE;
        const XrResult sessionResult =
            xrCreateSession(
                gOpenXRInstance,
                &sessionCreateInfo,
                &session);
        if (XR_FAILED(sessionResult) || session == XR_NULL_HANDLE)
        {
            KAI_Log("[OPENXR-SESSION] Create=FAILED Backend=%s Result=%d SystemId=%llu GameDevice=%p AdapterLuid=%08lX-%08lX OpenXRAdapterLuid=%08lX-%08lX GameFeatureLevel=0x%X(%s) OpenXRMinFeatureLevel=0x%X(%s) SessionState=NOT_CREATED PoseSession=NOT_STARTED FallbackToStub=YES HeadsetAgnostic=YES",
                kOpenXRBackendName,
                static_cast<int>(sessionResult),
                static_cast<unsigned long long>(gOpenXRSystemId),
                gGameD3D11DeviceForOpenXRSession,
                adapterDesc.AdapterLuid.HighPart,
                adapterDesc.AdapterLuid.LowPart,
                gOpenXRD3D11RequiredAdapterLuid.HighPart,
                gOpenXRD3D11RequiredAdapterLuid.LowPart,
                static_cast<unsigned int>(gameFeatureLevel),
                FeatureLevelName(gameFeatureLevel),
                static_cast<unsigned int>(gOpenXRD3D11RequiredMinFeatureLevel),
                FeatureLevelName(gOpenXRD3D11RequiredMinFeatureLevel));
            if (gGameD3D11DeviceForOpenXRSession)
            {
                gGameD3D11DeviceForOpenXRSession->Release();
                gGameD3D11DeviceForOpenXRSession = nullptr;
            }
            InterlockedExchange(&gOpenXRSessionCreateBusy, 0);
            return;
        }

        gOpenXRSession = session;

        std::uint32_t referenceSpaceCount = 0;
        XrResult enumerateResult =
            xrEnumerateReferenceSpaces(
                gOpenXRSession,
                0,
                &referenceSpaceCount,
                nullptr);

        XrReferenceSpaceType referenceSpaces[16]{};
        constexpr std::uint32_t kReferenceSpaceCapacity =
            sizeof(referenceSpaces) / sizeof(referenceSpaces[0]);
        std::uint32_t writtenReferenceSpaceCount = 0;
        if (XR_SUCCEEDED(enumerateResult) && referenceSpaceCount > 0)
        {
            enumerateResult =
                xrEnumerateReferenceSpaces(
                    gOpenXRSession,
                    (std::min)(referenceSpaceCount, kReferenceSpaceCapacity),
                    &writtenReferenceSpaceCount,
                    referenceSpaces);
        }

        const bool localSupported =
            XR_SUCCEEDED(enumerateResult) &&
            IsReferenceSpaceSupported(
                referenceSpaces,
                writtenReferenceSpaceCount,
                XR_REFERENCE_SPACE_TYPE_LOCAL);
        const bool stageSupported =
            XR_SUCCEEDED(enumerateResult) &&
            IsReferenceSpaceSupported(
                referenceSpaces,
                writtenReferenceSpaceCount,
                XR_REFERENCE_SPACE_TYPE_STAGE);

        XrResult localResult = XR_ERROR_VALIDATION_FAILURE;
        XrResult stageResult = XR_ERROR_VALIDATION_FAILURE;
        if (localSupported)
            localResult =
                CreateIdentityReferenceSpace(
                    gOpenXRSession,
                    XR_REFERENCE_SPACE_TYPE_LOCAL,
                    gOpenXRLocalSpace);
        if (stageSupported)
            stageResult =
                CreateIdentityReferenceSpace(
                    gOpenXRSession,
                    XR_REFERENCE_SPACE_TYPE_STAGE,
                    gOpenXRStageSpace);

        KAI_Log("[OPENXR-SESSION] Create=OK Backend=%s Session=%p SystemId=%llu GameDevice=%p AdapterLuid=%08lX-%08lX ReferenceSpaceEnumerateResult=%d ReferenceSpaceCount=%u WrittenReferenceSpaceCount=%u LocalSupported=%s LocalCreateResult=%d LocalSpace=%p StageSupported=%s StageCreateResult=%d StageSpace=%p SessionCreated=YES SessionBegun=NO KeepDiagnosticSessionAlive=%s BeginSessionPolicy=DEFER_UNTIL_LAYERS_READY FrameWait=NO PoseLocate=NO CameraPoseSource=OPENXR_LOCATED_VIEW_CENTER_POSE_THEN_SHARED_MEMORY_THEN_STUB HeadsetTakeoverAvoided=YES HeadsetAgnostic=YES",
            kOpenXRBackendName,
            gOpenXRSession,
            static_cast<unsigned long long>(gOpenXRSystemId),
            gGameD3D11DeviceForOpenXRSession,
            adapterDesc.AdapterLuid.HighPart,
            adapterDesc.AdapterLuid.LowPart,
            static_cast<int>(enumerateResult),
            static_cast<unsigned int>(referenceSpaceCount),
            static_cast<unsigned int>(writtenReferenceSpaceCount),
            localSupported ? "YES" : "NO",
            static_cast<int>(localResult),
            gOpenXRLocalSpace,
            stageSupported ? "YES" : "NO",
            static_cast<int>(stageResult),
            gOpenXRStageSpace,
            kOpenXRKeepDiagnosticSessionAlive ? "YES" : "NO");
        KAI_Log("[OPENXR-EVENT-POLL] Enabled=%s Session=%p CurrentState=%d(%s) BeginSessionPolicy=DEFER_UNTIL_LAYERS_READY FrameWait=NO PoseLocate=NO CameraPoseSource=OPENXR_LOCATED_VIEW_CENTER_POSE_THEN_SHARED_MEMORY_THEN_STUB HeadsetTakeoverAvoided=YES HeadsetAgnostic=YES",
            kOpenXRKeepDiagnosticSessionAlive ?
                "YES" :
                "NO_TRANSIENT_DIAGNOSTIC_SESSION_TEARDOWN_AFTER_RESOURCE_PROBE",
            gOpenXRSession,
            static_cast<int>(gOpenXRSessionState),
            SessionStateName(gOpenXRSessionState));

        for (std::uint32_t index = 0; index < writtenReferenceSpaceCount; ++index)
        {
            KAI_Log("[OPENXR-REFERENCE-SPACE] Index=%u Type=%d(%s) SessionBegun=NO PoseLocate=NO HeadsetAgnostic=YES",
                static_cast<unsigned int>(index),
                static_cast<int>(referenceSpaces[index]),
                ReferenceSpaceTypeName(referenceSpaces[index]));
        }

        DiscoverOpenXRSwapchainFormats(gOpenXRSession);
        CreateOpenXRColorSwapchainsIfReady(gOpenXRSession);
        ProbeOpenXRSwapchainAcquireReleaseIfReady();
        KAI_Log("[OPENXR-SESSION] ProjectionSubmit=DEFERRED_UNTIL_NEXT_PRESENT Session=%p SwapchainsReady=%s FirstProjectionFrameNeedsGameSwapChain=YES StartupNoSwapChainFrame=DISABLED FramePolicy=%s HeadsetAgnostic=YES",
            gOpenXRSession,
            gOpenXRColorSwapchainsReady ? "YES" : "NO",
            kOpenXRSubmitProjectionFramesUntilShutdown ?
                "UNTIL_SHUTDOWN" :
                "BOUNDED_DIAGNOSTIC");

        if (!kOpenXRKeepDiagnosticSessionAlive)
        {
            InterlockedExchange(&gOpenXRDiagnosticSessionProbeCompleted, 1);
            InterlockedIncrement(&gOpenXRDiagnosticSessionTeardowns);
            KAI_Log("[OPENXR-SESSION] DiagnosticProbe=COMPLETE Action=IMMEDIATE_TEARDOWN Session=%p SwapchainsEverReady=%s Reason=TRANSIENT_SINGLE_PROJECTION_LAYER_DIAGNOSTIC_COMPLETE SingleFrameProbeAttempts=%ld SingleFrameProbeSuccesses=%ld SingleFrameProbeFailures=%ld FrameWaits=%ld FrameBegins=%ld FrameEnds=%ld FrameFailures=%ld ViewLocateAttempts=%ld ViewLocateSuccesses=%ld ViewLocateFailures=%ld ProjectionLayerAttempts=%ld ProjectionLayerSuccesses=%ld ProjectionLayerFailures=%ld EndSessionPolicy=ONLY_ON_STOPPING PoseLocate=YES ProjectionLayer=YES_OR_FAILED_SEE_COUNTERS HeadsetAgnostic=YES",
                gOpenXRSession,
                gOpenXRColorSwapchainsEverReady ? "YES" : "NO",
                static_cast<long>(
                    InterlockedCompareExchange(
                        &gOpenXRTransientBeginEndHandshakeAttempts,
                        0,
                        0)),
                static_cast<long>(
                    InterlockedCompareExchange(
                        &gOpenXRTransientBeginEndHandshakeSuccesses,
                        0,
                        0)),
                static_cast<long>(
                    InterlockedCompareExchange(
                        &gOpenXRTransientBeginEndHandshakeFailures,
                        0,
                        0)),
                static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameWaits, 0, 0)),
                static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameBegins, 0, 0)),
                static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameEnds, 0, 0)),
                static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameFailures, 0, 0)),
                static_cast<long>(InterlockedCompareExchange(&gOpenXRViewLocateAttempts, 0, 0)),
                static_cast<long>(InterlockedCompareExchange(&gOpenXRViewLocateSuccesses, 0, 0)),
                static_cast<long>(InterlockedCompareExchange(&gOpenXRViewLocateFailures, 0, 0)),
                static_cast<long>(InterlockedCompareExchange(&gOpenXRProjectionLayerAttempts, 0, 0)),
                static_cast<long>(InterlockedCompareExchange(&gOpenXRProjectionLayerSuccesses, 0, 0)),
                static_cast<long>(InterlockedCompareExchange(&gOpenXRProjectionLayerFailures, 0, 0)));
            DestroyOpenXRSessionResources("DIAGNOSTIC_PROBE_COMPLETE");
            CreateOpenXRBridgeResourcesIfReady(device);
        }

        InterlockedExchange(&gOpenXRSessionCreateBusy, 0);
    }

    void PollOpenXREvents()
    {
        if (gOpenXRInstance == XR_NULL_HANDLE)
            return;

        InterlockedIncrement(&gOpenXREventPolls);

        for (;;)
        {
            XrEventDataBuffer eventData{ XR_TYPE_EVENT_DATA_BUFFER };
            const XrResult result = xrPollEvent(gOpenXRInstance, &eventData);
            if (result == XR_EVENT_UNAVAILABLE)
                return;

            if (XR_FAILED(result))
            {
                const LONG failureIndex =
                    InterlockedIncrement(&gOpenXREventFailures);
                if (failureIndex <= 8)
                {
                    KAI_Log("[OPENXR-EVENT-POLL] Result=%d FailureIndex=%ld Session=%p LastSessionState=%d(%s) SessionBegun=%s BeginSessionPolicy=DEFER_UNTIL_LAYERS_READY FallbackToStub=YES HeadsetAgnostic=YES",
                        static_cast<int>(result),
                        static_cast<long>(failureIndex),
                        gOpenXRSession,
                        static_cast<int>(gOpenXRSessionState),
                        SessionStateName(gOpenXRSessionState),
                        IsOpenXRSessionBegun() ? "YES" : "NO");
                }
                return;
            }

            if (eventData.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED)
            {
                const XrEventDataSessionStateChanged* stateEvent =
                    reinterpret_cast<const XrEventDataSessionStateChanged*>(&eventData);
                const bool matchesCurrentSession =
                    gOpenXRSession != XR_NULL_HANDLE &&
                    stateEvent->session == gOpenXRSession;
                const XrSessionState oldState = gOpenXRSessionState;
                if (matchesCurrentSession && stateEvent->state != gOpenXRSessionState)
                {
                    gOpenXRSessionState = stateEvent->state;
                    InterlockedIncrement(&gOpenXRSessionStateChanges);
                }

                const LONG logIndex = InterlockedIncrement(&gOpenXREventLogs);
                if (logIndex <= 32)
                {
                    KAI_Log("[OPENXR-SESSION-STATE] EventLog=%ld Session=%p MatchesCurrentSession=%s OldState=%d(%s) NewState=%d(%s) Time=%lld SessionBegun=%s BeginSessionPolicy=DEFER_UNTIL_LAYERS_READY BeginSessionNow=%s FrameWait=NO PoseLocate=NO CameraPoseSource=OPENXR_LOCATED_VIEW_CENTER_POSE_THEN_SHARED_MEMORY_THEN_STUB HeadsetTakeoverAvoided=YES HeadsetAgnostic=YES",
                        static_cast<long>(logIndex),
                        stateEvent->session,
                        matchesCurrentSession ? "YES" : "NO",
                        static_cast<int>(oldState),
                        SessionStateName(oldState),
                        static_cast<int>(stateEvent->state),
                        SessionStateName(stateEvent->state),
                        static_cast<long long>(stateEvent->time),
                        IsOpenXRSessionBegun() ? "YES" : "NO",
                        matchesCurrentSession &&
                            stateEvent->state == XR_SESSION_STATE_READY &&
                            kOpenXRBeginSessionEnabled ? "YES" : "NO");
                }
                if (matchesCurrentSession && stateEvent->state == XR_SESSION_STATE_READY)
                    TryBeginOpenXRSessionOnReady();
                else if (matchesCurrentSession &&
                    stateEvent->state == XR_SESSION_STATE_STOPPING)
                {
                    EndOpenXRSessionIfBegun("SESSION_STATE_STOPPING");
                }
                continue;
            }

            const LONG logIndex = InterlockedIncrement(&gOpenXREventLogs);
            if (logIndex <= 32)
            {
                KAI_Log("[OPENXR-EVENT] EventLog=%ld Type=%d(%s) Session=%p LastSessionState=%d(%s) SessionBegun=%s BeginSessionPolicy=DEFER_UNTIL_LAYERS_READY FrameWait=NO PoseLocate=NO CameraPoseSource=OPENXR_LOCATED_VIEW_CENTER_POSE_THEN_SHARED_MEMORY_THEN_STUB HeadsetTakeoverAvoided=YES HeadsetAgnostic=YES",
                    static_cast<long>(logIndex),
                    static_cast<int>(eventData.type),
                    EventTypeName(eventData.type),
                    gOpenXRSession,
                    static_cast<int>(gOpenXRSessionState),
                    SessionStateName(gOpenXRSessionState),
                    IsOpenXRSessionBegun() ? "YES" : "NO");
            }
        }
    }

    void LogGameD3D11DeviceFromSwapChain(IDXGISwapChain* swapChain)
    {
        if (!swapChain)
            return;

        const bool logVerboseCapture =
            InterlockedCompareExchange(&gGameD3D11DeviceLogs, 1, 0) == 0;
        const bool openXRReady =
            gOpenXRInstance != XR_NULL_HANDLE &&
            gOpenXRSystemId != XR_NULL_SYSTEM_ID &&
            gOpenXRD3D11RequirementsValid;
        const bool diagnosticProbeCompleted =
            InterlockedCompareExchange(
                &gOpenXRDiagnosticSessionProbeCompleted,
                0,
                0) != 0;
        const ULONGLONG now = GetTickCount64();
        const bool canRetrySession =
            openXRReady &&
            gOpenXRSession == XR_NULL_HANDLE &&
            !diagnosticProbeCompleted &&
            (!gLastGameD3D11SessionAttemptMs ||
                now - gLastGameD3D11SessionAttemptMs >=
                    kOpenXRSessionRetryIntervalMs);

        if (!logVerboseCapture && !canRetrySession)
            return;

        ID3D11Device* device = nullptr;
        HRESULT hr =
            swapChain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&device));
        if (FAILED(hr) || !device)
        {
            if (logVerboseCapture)
            {
                KAI_Log("[D3D11-GAME-DEVICE] Capture=FAILED Stage=IDXGISwapChain::GetDevice HResult=0x%08lX OpenXRAdapterKnown=%s PoseSession=NOT_STARTED FallbackToStub=YES",
                    static_cast<unsigned long>(hr),
                    gOpenXRD3D11RequirementsValid ? "YES" : "NO");
            }
            return;
        }

        IDXGIDevice* dxgiDevice = nullptr;
        IDXGIAdapter* adapter = nullptr;
        DXGI_ADAPTER_DESC adapterDesc{};
        HRESULT queryHr = device->QueryInterface(
            __uuidof(IDXGIDevice),
            reinterpret_cast<void**>(&dxgiDevice));
        HRESULT adapterHr = E_FAIL;
        HRESULT descHr = E_FAIL;
        if (SUCCEEDED(queryHr) && dxgiDevice)
        {
            adapterHr = dxgiDevice->GetAdapter(&adapter);
            if (SUCCEEDED(adapterHr) && adapter)
                descHr = adapter->GetDesc(&adapterDesc);
        }

        char adapterName[128]{};
        if (SUCCEEDED(descHr))
            WideToUtf8(adapterDesc.Description, adapterName, sizeof(adapterName));

        DXGI_SWAP_CHAIN_DESC swapChainDesc{};
        const HRESULT swapChainDescHr = swapChain->GetDesc(&swapChainDesc);
        if (SUCCEEDED(swapChainDescHr))
        {
            gGameSwapChainFormat = swapChainDesc.BufferDesc.Format;
            gGameSwapChainSampleDesc = swapChainDesc.SampleDesc;
            gGameSwapChainSwapEffect = swapChainDesc.SwapEffect;
            gGameSwapChainBufferCount = swapChainDesc.BufferCount;
            gGameSwapChainFlags = swapChainDesc.Flags;
            gGameSwapChainDescValid = true;
        }

        IDXGISwapChain3* swapChain3 = nullptr;
        const HRESULT swapChain3Hr =
            swapChain->QueryInterface(
                __uuidof(IDXGISwapChain3),
                reinterpret_cast<void**>(&swapChain3));
        HRESULT hdrColorSpaceSupportHr = E_NOINTERFACE;
        HRESULT sdrColorSpaceSupportHr = E_NOINTERFACE;
        UINT hdrColorSpaceSupport = 0;
        UINT sdrColorSpaceSupport = 0;
        if (SUCCEEDED(swapChain3Hr) && swapChain3)
        {
            hdrColorSpaceSupportHr =
                swapChain3->CheckColorSpaceSupport(
                    DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020,
                    &hdrColorSpaceSupport);
            sdrColorSpaceSupportHr =
                swapChain3->CheckColorSpaceSupport(
                    DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709,
                    &sdrColorSpaceSupport);
        }

        gGameSwapChainHDRLikely =
            gGameSwapChainDescValid &&
            IsHdrDxgiFormat(gGameSwapChainFormat);

        const bool gameMSAA =
            gGameSwapChainDescValid && gGameSwapChainSampleDesc.Count > 1;
        const bool gameFlipModel =
            gGameSwapChainDescValid &&
            (gGameSwapChainSwapEffect == DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL ||
                gGameSwapChainSwapEffect == DXGI_SWAP_EFFECT_FLIP_DISCARD);

        const D3D_FEATURE_LEVEL gameFeatureLevel = device->GetFeatureLevel();
        const bool adapterMatchesOpenXR =
            gOpenXRD3D11RequirementsValid &&
            SUCCEEDED(descHr) &&
            SameLuid(adapterDesc.AdapterLuid, gOpenXRD3D11RequiredAdapterLuid);
        const bool featureLevelOk =
            !gOpenXRD3D11RequirementsValid ||
            gameFeatureLevel >= gOpenXRD3D11RequiredMinFeatureLevel;

        if (logVerboseCapture)
        {
            KAI_Log("[D3D11-GAME-DEVICE] Capture=%s PresentCalls=%ld SwapChain=%p Device=%p QueryDxgiHResult=0x%08lX GetAdapterHResult=0x%08lX GetDescHResult=0x%08lX AdapterName=\"%s\" AdapterLuid=%08lX-%08lX FeatureLevel=0x%X(%s) OpenXRAdapterKnown=%s OpenXRAdapterLuid=%08lX-%08lX AdapterMatchesOpenXR=%s OpenXRMinFeatureLevel=0x%X(%s) FeatureLevelMeetsOpenXR=%s SwapChainDescResult=0x%08lX BackBuffer=%ux%u Format=%d(%s) Refresh=%u/%u Samples=%u Quality=%u GameMSAA=%s BufferCount=%u SwapEffect=%d(%s) FlipModel=%s Flags=0x%08X SwapChain3Result=0x%08lX HDRColorSpaceSupportResult=0x%08lX HDRColorSpaceSupportFlags=0x%08X SDRColorSpaceSupportResult=0x%08lX SDRColorSpaceSupportFlags=0x%08X GameHDRLikely=%s FutureOpenXRColorFormatPolicy=%s FutureResolveForGameMSAA=%s SessionRetryEnabled=%s DiagnosticProbeCompleted=%s SessionRetryIntervalMs=%lu PoseSession=NOT_STARTED FallbackToStub=YES HeadsetAgnostic=YES",
                SUCCEEDED(descHr) ? "OK" : "PARTIAL",
                static_cast<long>(InterlockedCompareExchange(&gGameD3D11PresentCalls, 0, 0)),
                swapChain,
                device,
                static_cast<unsigned long>(queryHr),
                static_cast<unsigned long>(adapterHr),
                static_cast<unsigned long>(descHr),
                adapterName,
                SUCCEEDED(descHr) ? adapterDesc.AdapterLuid.HighPart : 0,
                SUCCEEDED(descHr) ? adapterDesc.AdapterLuid.LowPart : 0,
                static_cast<unsigned int>(gameFeatureLevel),
                FeatureLevelName(gameFeatureLevel),
                gOpenXRD3D11RequirementsValid ? "YES" : "NO",
                gOpenXRD3D11RequirementsValid ? gOpenXRD3D11RequiredAdapterLuid.HighPart : 0,
                gOpenXRD3D11RequirementsValid ? gOpenXRD3D11RequiredAdapterLuid.LowPart : 0,
                adapterMatchesOpenXR ? "YES" : "NO",
                static_cast<unsigned int>(gOpenXRD3D11RequiredMinFeatureLevel),
                FeatureLevelName(gOpenXRD3D11RequiredMinFeatureLevel),
                featureLevelOk ? "YES" : "NO",
                static_cast<unsigned long>(swapChainDescHr),
                SUCCEEDED(swapChainDescHr) ?
                    swapChainDesc.BufferDesc.Width : 0,
                SUCCEEDED(swapChainDescHr) ?
                    swapChainDesc.BufferDesc.Height : 0,
                SUCCEEDED(swapChainDescHr) ?
                    static_cast<int>(swapChainDesc.BufferDesc.Format) : 0,
                SUCCEEDED(swapChainDescHr) ?
                    DxgiFormatName(swapChainDesc.BufferDesc.Format) : "UNKNOWN",
                SUCCEEDED(swapChainDescHr) ?
                    swapChainDesc.BufferDesc.RefreshRate.Numerator : 0,
                SUCCEEDED(swapChainDescHr) ?
                    swapChainDesc.BufferDesc.RefreshRate.Denominator : 0,
                SUCCEEDED(swapChainDescHr) ?
                    swapChainDesc.SampleDesc.Count : 0,
                SUCCEEDED(swapChainDescHr) ?
                    swapChainDesc.SampleDesc.Quality : 0,
                gameMSAA ? "YES" : "NO",
                SUCCEEDED(swapChainDescHr) ? swapChainDesc.BufferCount : 0,
                SUCCEEDED(swapChainDescHr) ?
                    static_cast<int>(swapChainDesc.SwapEffect) : -1,
                SUCCEEDED(swapChainDescHr) ?
                    DxgiSwapEffectName(swapChainDesc.SwapEffect) : "UNKNOWN",
                gameFlipModel ? "YES" : "NO",
                SUCCEEDED(swapChainDescHr) ? swapChainDesc.Flags : 0,
                static_cast<unsigned long>(swapChain3Hr),
                static_cast<unsigned long>(hdrColorSpaceSupportHr),
                hdrColorSpaceSupport,
                static_cast<unsigned long>(sdrColorSpaceSupportHr),
                sdrColorSpaceSupport,
                gGameSwapChainHDRLikely ? "YES" : "NO",
                gGameSwapChainHDRLikely ? "PREFER_HDR_RUNTIME_FORMAT" : "PREFER_SDR_SRGB_RUNTIME_FORMAT",
                gameMSAA ? "YES" : "NO",
                canRetrySession ? "YES" :
                    (diagnosticProbeCompleted ?
                        "NO_DIAGNOSTIC_PROBE_ALREADY_COMPLETED" :
                        "WAITING_FOR_OPENXR_READY_OR_THROTTLE"),
                diagnosticProbeCompleted ? "YES" : "NO",
                static_cast<unsigned long>(kOpenXRSessionRetryIntervalMs));
        }

        if (SUCCEEDED(descHr) && canRetrySession)
        {
            gLastGameD3D11SessionAttemptMs = now;
            TryCreateOpenXRSessionFromGameD3D11Device(
                device,
                adapterDesc,
                gameFeatureLevel);
        }

        if (adapter)
            adapter->Release();
        if (dxgiDevice)
            dxgiDevice->Release();
        if (swapChain3)
            swapChain3->Release();
        device->Release();
    }

    bool TryConnectSharedPoseBridge()
    {
        if (gSharedPoseView)
            return true;

        if (InterlockedCompareExchange(&gSharedPoseConnectBusy, 1, 0) != 0)
            return false;

        if (gSharedPoseView)
        {
            InterlockedExchange(&gSharedPoseConnectBusy, 0);
            return true;
        }

        const ULONGLONG now = GetTickCount64();
        if (gLastSharedPoseConnectAttemptMs &&
            now - gLastSharedPoseConnectAttemptMs < kSharedPoseReconnectIntervalMs)
        {
            InterlockedExchange(&gSharedPoseConnectBusy, 0);
            return false;
        }
        gLastSharedPoseConnectAttemptMs = now;
        InterlockedIncrement(&gSharedPoseConnectAttempts);

        HANDLE mapping = OpenFileMappingA(
            FILE_MAP_READ,
            FALSE,
            kSharedPoseMappingName);
        if (!mapping)
        {
            InterlockedExchange(&gSharedPoseConnectBusy, 0);
            return false;
        }

        const void* view = MapViewOfFile(
            mapping,
            FILE_MAP_READ,
            0,
            0,
            sizeof(SharedPosePacketV1));
        if (!view)
        {
            CloseHandle(mapping);
            InterlockedExchange(&gSharedPoseConnectBusy, 0);
            return false;
        }

        gSharedPoseMapping = mapping;
        gSharedPoseView = view;
        InterlockedIncrement(&gSharedPoseConnectSuccesses);
        KAI_Log("[POSE-PROVIDER-BRIDGE] SharedMemoryConnected=YES Mapping=%s Version=%u PacketBytes=%u FallbackAvailable=YES",
            kSharedPoseMappingName,
            static_cast<unsigned int>(kSharedPoseVersion),
            static_cast<unsigned int>(sizeof(SharedPosePacketV1)));
        InterlockedExchange(&gSharedPoseConnectBusy, 0);
        return true;
    }

    void CloseSharedPoseBridge()
    {
        if (gSharedPoseView)
        {
            UnmapViewOfFile(gSharedPoseView);
            gSharedPoseView = nullptr;
        }
        if (gSharedPoseMapping)
        {
            CloseHandle(gSharedPoseMapping);
            gSharedPoseMapping = nullptr;
        }
    }

    bool TryReadSharedMemoryPose(HeadsetPose& pose)
    {
        if (!TryConnectSharedPoseBridge() || !gSharedPoseView)
            return false;

        SharedPosePacketV1 first{};
        SharedPosePacketV1 second{};
        if (!SafeReadBytes(gSharedPoseView, &first, sizeof(first)) ||
            !SafeReadBytes(gSharedPoseView, &second, sizeof(second)))
        {
            InterlockedIncrement(&gSharedPoseInvalidSamples);
            return false;
        }

        if (first.sequence != second.sequence ||
            (second.sequence & 1U) != 0 ||
            second.magic != kSharedPoseMagic ||
            second.version != kSharedPoseVersion ||
            second.size < sizeof(SharedPosePacketV1))
        {
            InterlockedIncrement(&gSharedPoseInvalidSamples);
            return false;
        }

        const bool hasQuaternion =
            (second.flags & kSharedPoseFlagOrientationQuaternion) != 0;
        const bool hasEuler =
            (second.flags & kSharedPoseFlagEulerRadians) != 0;
        const bool hasTranslation =
            (second.flags & kSharedPoseFlagLocalTranslation) != 0;
        if (!hasQuaternion && !hasEuler && !hasTranslation)
        {
            InterlockedIncrement(&gSharedPoseInvalidSamples);
            return false;
        }

        HeadsetPose candidate{};
        if (hasQuaternion)
        {
            if (!IsFiniteVector(second.orientationQuaternion, 4))
            {
                InterlockedIncrement(&gSharedPoseInvalidSamples);
                return false;
            }
            memcpy(
                candidate.orientationQuaternion,
                second.orientationQuaternion,
                sizeof(candidate.orientationQuaternion));
            candidate.useOrientationQuaternion = true;
        }
        else if (hasEuler)
        {
            if (!IsFiniteVector(second.yawPitchRollRadians, 3))
            {
                InterlockedIncrement(&gSharedPoseInvalidSamples);
                return false;
            }
            candidate.yawRadians = second.yawPitchRollRadians[0];
            candidate.pitchRadians = second.yawPitchRollRadians[1];
            candidate.rollRadians = second.yawPitchRollRadians[2];
        }

        if (hasTranslation)
        {
            if (!IsFiniteVector(second.localTranslation, 3))
            {
                InterlockedIncrement(&gSharedPoseInvalidSamples);
                return false;
            }
            const float scale =
                IsFiniteFloat(second.worldScale) &&
                    fabsf(second.worldScale) > 0.000001f
                    ? second.worldScale
                    : 1.0f;
            candidate.localTranslation[0] = second.localTranslation[0] * scale;
            candidate.localTranslation[1] = second.localTranslation[1] * scale;
            candidate.localTranslation[2] = second.localTranslation[2] * scale;
        }

        candidate.valid = true;
        pose = candidate;
        InterlockedIncrement(&gSharedPoseSamples);
        return true;
    }

    void LogOpenXRLoaderProbe()
    {
        std::uint32_t extensionCount = 0;
        const XrResult result =
            xrEnumerateInstanceExtensionProperties(
                nullptr,
                0,
                &extensionCount,
                nullptr);

        KAI_Log("[OPENXR-LOADER] InProcess=YES LoaderLinked=YES Probe=xrEnumerateInstanceExtensionProperties Result=%d Success=%s ExtensionCount=%u PoseSession=NOT_STARTED SeparatePoseFeederExe=REMOVED LoaderDllExpectedBesideP5RVRDll=YES",
            static_cast<int>(result),
            XR_SUCCEEDED(result) ? "YES" : "NO",
            static_cast<unsigned int>(extensionCount));
    }

    bool IsOpenXRExtensionAvailable(const char* extensionName)
    {
        if (!extensionName || !extensionName[0])
            return false;

        std::uint32_t extensionCount = 0;
        XrResult result =
            xrEnumerateInstanceExtensionProperties(
                nullptr,
                0,
                &extensionCount,
                nullptr);
        if (XR_FAILED(result) || extensionCount == 0)
            return false;

        XrExtensionProperties extensions[128]{};
        constexpr std::uint32_t kExtensionCapacity =
            sizeof(extensions) / sizeof(extensions[0]);
        const std::uint32_t cappedExtensionCount =
            (std::min)(extensionCount, kExtensionCapacity);
        for (std::uint32_t index = 0; index < cappedExtensionCount; ++index)
            extensions[index].type = XR_TYPE_EXTENSION_PROPERTIES;

        std::uint32_t writtenExtensionCount = 0;
        result =
            xrEnumerateInstanceExtensionProperties(
                nullptr,
                cappedExtensionCount,
                &writtenExtensionCount,
                extensions);
        if (XR_FAILED(result))
            return false;

        for (std::uint32_t index = 0; index < writtenExtensionCount; ++index)
        {
            if (strcmp(extensions[index].extensionName, extensionName) == 0)
                return true;
        }

        return false;
    }

    void LogOpenXRD3D11GraphicsRequirements(XrInstance instance, XrSystemId systemId)
    {
        if (instance == XR_NULL_HANDLE || systemId == XR_NULL_SYSTEM_ID)
            return;

        PFN_xrGetD3D11GraphicsRequirementsKHR getD3D11Requirements = nullptr;
        const XrResult procResult =
            xrGetInstanceProcAddr(
                instance,
                "xrGetD3D11GraphicsRequirementsKHR",
                reinterpret_cast<PFN_xrVoidFunction*>(&getD3D11Requirements));
        if (XR_FAILED(procResult) || !getD3D11Requirements)
        {
            KAI_Log("[OPENXR-D3D11] Requirements=FAILED Backend=%s Stage=xrGetInstanceProcAddr Result=%d HasFunction=%s PoseSession=NOT_STARTED FallbackToStub=YES",
                kOpenXRBackendName,
                static_cast<int>(procResult),
                getD3D11Requirements ? "YES" : "NO");
            return;
        }

        XrGraphicsRequirementsD3D11KHR requirements{
            XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR
        };
        const XrResult requirementsResult =
            getD3D11Requirements(instance, systemId, &requirements);
        if (XR_SUCCEEDED(requirementsResult))
        {
            gOpenXRD3D11RequiredAdapterLuid = requirements.adapterLuid;
            gOpenXRD3D11RequiredMinFeatureLevel = requirements.minFeatureLevel;
            gOpenXRD3D11RequirementsValid = true;
        }
        KAI_Log("[OPENXR-D3D11] Requirements=%s Backend=%s Result=%d AdapterLuid=%08lX-%08lX MinFeatureLevel=0x%X PoseSession=NOT_STARTED FallbackToStub=YES",
            XR_SUCCEEDED(requirementsResult) ? "OK" : "FAILED",
            kOpenXRBackendName,
            static_cast<int>(requirementsResult),
            requirements.adapterLuid.HighPart,
            requirements.adapterLuid.LowPart,
            static_cast<unsigned int>(requirements.minFeatureLevel));
    }

    void LogOpenXRPrimaryStereoViewConfiguration(
        XrInstance instance,
        XrSystemId systemId)
    {
        gOpenXRPrimaryStereoViewConfigValid = false;
        gOpenXRPrimaryStereoViewCount = 0;
        gOpenXREyeRecommendedWidth = 0;
        gOpenXREyeRecommendedHeight = 0;
        gOpenXREyeRecommendedSamples = 0;
        gOpenXREyeMaxSamples = 0;
        gOpenXRPlannedSwapchainSamples = 0;

        if (instance == XR_NULL_HANDLE || systemId == XR_NULL_SYSTEM_ID)
            return;

        XrViewConfigurationProperties properties{
            XR_TYPE_VIEW_CONFIGURATION_PROPERTIES
        };
        const XrResult propertiesResult =
            xrGetViewConfigurationProperties(
                instance,
                systemId,
                XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                &properties);

        std::uint32_t viewCount = 0;
        XrViewConfigurationView views[2]{
            { XR_TYPE_VIEW_CONFIGURATION_VIEW },
            { XR_TYPE_VIEW_CONFIGURATION_VIEW }
        };
        const XrResult viewsResult =
            xrEnumerateViewConfigurationViews(
                instance,
                systemId,
                XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                static_cast<std::uint32_t>(sizeof(views) / sizeof(views[0])),
                &viewCount,
                views);

        const bool hasLeft = XR_SUCCEEDED(viewsResult) && viewCount >= 1;
        const bool hasRight = XR_SUCCEEDED(viewsResult) && viewCount >= 2;
        if (hasLeft && hasRight)
        {
            gOpenXRPrimaryStereoViewConfigValid = true;
            gOpenXRPrimaryStereoViewCount = viewCount;
            gOpenXREyeRecommendedWidth = views[0].recommendedImageRectWidth;
            gOpenXREyeRecommendedHeight = views[0].recommendedImageRectHeight;
            gOpenXREyeRecommendedSamples =
                views[0].recommendedSwapchainSampleCount;
            gOpenXREyeMaxSamples = views[0].maxSwapchainSampleCount;
            gOpenXRPlannedSwapchainSamples = gOpenXREyeRecommendedSamples;
        }

        KAI_Log("[OPENXR-STEREO-VIEW-CONFIG] Backend=%s PropertiesResult=%d ViewsResult=%d ViewCount=%u FovMutable=%s LeftRecommended=%ux%u LeftMax=%ux%u LeftSamples=%u/%u RightRecommended=%ux%u RightMax=%ux%u RightSamples=%u/%u PoseSession=NOT_STARTED FallbackToStub=YES",
            kOpenXRBackendName,
            static_cast<int>(propertiesResult),
            static_cast<int>(viewsResult),
            static_cast<unsigned int>(viewCount),
            XR_SUCCEEDED(propertiesResult) && properties.fovMutable ? "YES" : "NO",
            hasLeft ? views[0].recommendedImageRectWidth : 0,
            hasLeft ? views[0].recommendedImageRectHeight : 0,
            hasLeft ? views[0].maxImageRectWidth : 0,
            hasLeft ? views[0].maxImageRectHeight : 0,
            hasLeft ? views[0].recommendedSwapchainSampleCount : 0,
            hasLeft ? views[0].maxSwapchainSampleCount : 0,
            hasRight ? views[1].recommendedImageRectWidth : 0,
            hasRight ? views[1].recommendedImageRectHeight : 0,
            hasRight ? views[1].maxImageRectWidth : 0,
            hasRight ? views[1].maxImageRectHeight : 0,
            hasRight ? views[1].recommendedSwapchainSampleCount : 0,
            hasRight ? views[1].maxSwapchainSampleCount : 0);
    }

    void SelectOpenXREnvironmentBlendMode(
        XrInstance instance,
        XrSystemId systemId)
    {
        gOpenXREnvironmentBlendModeValid = false;
        gOpenXREnvironmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;

        if (instance == XR_NULL_HANDLE || systemId == XR_NULL_SYSTEM_ID)
            return;

        std::uint32_t modeCount = 0;
        XrResult result =
            xrEnumerateEnvironmentBlendModes(
                instance,
                systemId,
                XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                0,
                &modeCount,
                nullptr);

        XrEnvironmentBlendMode modes[8]{};
        constexpr std::uint32_t kModeCapacity =
            sizeof(modes) / sizeof(modes[0]);
        std::uint32_t writtenModeCount = 0;
        if (XR_SUCCEEDED(result) && modeCount > 0)
        {
            result =
                xrEnumerateEnvironmentBlendModes(
                    instance,
                    systemId,
                    XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                    (std::min)(modeCount, kModeCapacity),
                    &writtenModeCount,
                    modes);
        }

        bool hasOpaque = false;
        for (std::uint32_t index = 0; index < writtenModeCount; ++index)
        {
            if (modes[index] == XR_ENVIRONMENT_BLEND_MODE_OPAQUE)
                hasOpaque = true;
        }

        if (XR_SUCCEEDED(result) && writtenModeCount > 0)
        {
            gOpenXREnvironmentBlendMode =
                hasOpaque ? XR_ENVIRONMENT_BLEND_MODE_OPAQUE : modes[0];
            gOpenXREnvironmentBlendModeValid = true;
        }

        KAI_Log("[OPENXR-BLEND-MODE] Backend=%s Result=%d ModeCount=%u WrittenModeCount=%u SelectedValid=%s Selected=%d(%s) PreferOpaque=%s FallbackToFirstSupported=%s HeadsetAgnostic=YES",
            kOpenXRBackendName,
            static_cast<int>(result),
            static_cast<unsigned int>(modeCount),
            static_cast<unsigned int>(writtenModeCount),
            gOpenXREnvironmentBlendModeValid ? "YES" : "NO",
            static_cast<int>(gOpenXREnvironmentBlendMode),
            EnvironmentBlendModeName(gOpenXREnvironmentBlendMode),
            hasOpaque ? "YES" : "NO",
            !hasOpaque && gOpenXREnvironmentBlendModeValid ? "YES" : "NO");

        for (std::uint32_t index = 0; index < writtenModeCount; ++index)
        {
            KAI_Log("[OPENXR-BLEND-MODE] Index=%u Mode=%d(%s) ViewConfiguration=PRIMARY_STEREO",
                static_cast<unsigned int>(index),
                static_cast<int>(modes[index]),
                EnvironmentBlendModeName(modes[index]));
        }
    }

    bool InitializeOpenXRInstanceSystemProbe()
    {
        if (gOpenXRInstance != XR_NULL_HANDLE &&
            gOpenXRSystemId != XR_NULL_SYSTEM_ID)
            return true;

        if (InterlockedCompareExchange(&gOpenXRInitializeBusy, 1, 0) != 0)
            return false;

        const LONG initializeAttempt =
            InterlockedIncrement(&gOpenXRInitializeAttempts);

        if (gOpenXRInstance == XR_NULL_HANDLE)
        {
            XrInstanceCreateInfo createInfo{ XR_TYPE_INSTANCE_CREATE_INFO };
            strcpy_s(
                createInfo.applicationInfo.applicationName,
                "P5R_VR");
            createInfo.applicationInfo.applicationVersion = 1;
            strcpy_s(
                createInfo.applicationInfo.engineName,
                "P5R_VR_InProcess");
            createInfo.applicationInfo.engineVersion = 1;
            createInfo.applicationInfo.apiVersion = XR_CURRENT_API_VERSION;

            gOpenXRD3D11ExtensionAvailable =
                IsOpenXRExtensionAvailable(XR_KHR_D3D11_ENABLE_EXTENSION_NAME);
            gOpenXRD3D11ExtensionEnabled = gOpenXRD3D11ExtensionAvailable;
            const char* enabledExtensions[1]{ XR_KHR_D3D11_ENABLE_EXTENSION_NAME };
            if (gOpenXRD3D11ExtensionEnabled)
            {
                createInfo.enabledExtensionCount = 1;
                createInfo.enabledExtensionNames = enabledExtensions;
            }

            XrInstance instance = XR_NULL_HANDLE;
            const XrResult createResult = xrCreateInstance(&createInfo, &instance);
            if (XR_FAILED(createResult))
            {
                InterlockedIncrement(&gOpenXRInitializeFailures);
                KAI_Log("[OPENXR-INSTANCE] Initialize=FAILED Backend=%s Attempt=%ld Stage=xrCreateInstance Result=%d RuntimeAvailable=NO_OR_UNUSABLE D3D11ExtensionAvailable=%s D3D11ExtensionEnabled=%s RetryEligible=YES RetryIntervalMs=%lu PoseSession=NOT_STARTED FallbackToStub=YES",
                    kOpenXRBackendName,
                    static_cast<long>(initializeAttempt),
                    static_cast<int>(createResult),
                    gOpenXRD3D11ExtensionAvailable ? "YES" : "NO",
                    gOpenXRD3D11ExtensionEnabled ? "YES" : "NO",
                    static_cast<unsigned long>(kOpenXRSystemRetryIntervalMs));
                InterlockedExchange(&gOpenXRInitializeBusy, 0);
                return false;
            }

            gOpenXRInstance = instance;
            KAI_Log("[OPENXR-INSTANCE] Create=OK Backend=%s Attempt=%ld Instance=%p D3D11ExtensionAvailable=%s D3D11ExtensionEnabled=%s HeldWhileSystemUnavailable=YES PoseSession=NOT_STARTED FallbackToStub=YES HeadsetAgnostic=YES",
                kOpenXRBackendName,
                static_cast<long>(initializeAttempt),
                gOpenXRInstance,
                gOpenXRD3D11ExtensionAvailable ? "YES" : "NO",
                gOpenXRD3D11ExtensionEnabled ? "YES" : "NO");
        }

        XrSystemGetInfo systemInfo{ XR_TYPE_SYSTEM_GET_INFO };
        systemInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
        XrSystemId systemId = XR_NULL_SYSTEM_ID;
        XrResult result = xrGetSystem(gOpenXRInstance, &systemInfo, &systemId);
        if (XR_FAILED(result) || systemId == XR_NULL_SYSTEM_ID)
        {
            InterlockedIncrement(&gOpenXRInitializeFailures);
            const LONG unavailableFailures =
                InterlockedIncrement(&gOpenXRSystemUnavailableFailures);
            const bool logThisAttempt =
                unavailableFailures <= kOpenXRSystemUnavailableVerboseAttempts ||
                (kOpenXRSystemUnavailablePeriodicAttempts > 0 &&
                    unavailableFailures % kOpenXRSystemUnavailablePeriodicAttempts == 0);
            if (logThisAttempt)
            {
                KAI_Log("[OPENXR-INSTANCE] Initialize=WAITING Backend=%s Attempt=%ld Stage=xrGetSystem Result=%d SystemId=%llu FormFactor=HEAD_MOUNTED_DISPLAY SystemUnavailable=YES UnavailableFailures=%ld LikelyHeadsetNotConnectedOrRuntimeNotReady=YES HeldInstance=%p RetryEligible=YES RetryIntervalMs=%lu PoseSession=NOT_STARTED FallbackToStub=YES HeadsetAgnostic=YES",
                    kOpenXRBackendName,
                    static_cast<long>(initializeAttempt),
                    static_cast<int>(result),
                    static_cast<unsigned long long>(systemId),
                    static_cast<long>(unavailableFailures),
                    gOpenXRInstance,
                    static_cast<unsigned long>(kOpenXRSystemRetryIntervalMs));
            }
            InterlockedExchange(&gOpenXRInitializeBusy, 0);
            return false;
        }

        XrSystemProperties systemProperties{ XR_TYPE_SYSTEM_PROPERTIES };
        result = xrGetSystemProperties(gOpenXRInstance, systemId, &systemProperties);
        if (XR_FAILED(result))
        {
            InterlockedIncrement(&gOpenXRInitializeFailures);
            KAI_Log("[OPENXR-INSTANCE] Initialize=FAILED Backend=%s Attempt=%ld Stage=xrGetSystemProperties Result=%d SystemId=%llu RetryEligible=YES RetryIntervalMs=%lu PoseSession=NOT_STARTED FallbackToStub=YES HeadsetAgnostic=YES",
                kOpenXRBackendName,
                static_cast<long>(initializeAttempt),
                static_cast<int>(result),
                static_cast<unsigned long long>(systemId),
                static_cast<unsigned long>(kOpenXRSystemRetryIntervalMs));
            InterlockedExchange(&gOpenXRInitializeBusy, 0);
            return false;
        }

        std::uint32_t viewConfigCount = 0;
        XrViewConfigurationType viewConfigs[8]{};
        constexpr std::uint32_t kViewConfigCapacity =
            sizeof(viewConfigs) / sizeof(viewConfigs[0]);
        const XrResult viewConfigResult =
            xrEnumerateViewConfigurations(
                gOpenXRInstance,
                systemId,
                kViewConfigCapacity,
                &viewConfigCount,
                viewConfigs);

        bool primaryStereoSupported = false;
        const std::uint32_t cappedViewConfigCount =
            (std::min)(
                viewConfigCount,
                kViewConfigCapacity);
        for (std::uint32_t index = 0; index < cappedViewConfigCount; ++index)
        {
            if (viewConfigs[index] == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
                primaryStereoSupported = true;
        }

        gOpenXRSystemId = systemId;
        KAI_Log("[OPENXR-INSTANCE] Initialize=OK Backend=%s Attempt=%ld Instance=%p SystemId=%llu SystemName=\"%s\" VendorId=%u MaxSwapchainImageWidth=%u MaxSwapchainImageHeight=%u MaxLayerCount=%u OrientationTracking=%s PositionTracking=%s ViewConfigResult=%d ViewConfigCount=%u PrimaryStereoSupported=%s RetriedAfterUnavailableFailures=%ld HeldInstanceBeforeSystem=YES PoseSession=NOT_STARTED FallbackToStub=YES HeadsetAgnostic=YES",
            kOpenXRBackendName,
            static_cast<long>(initializeAttempt),
            gOpenXRInstance,
            static_cast<unsigned long long>(gOpenXRSystemId),
            systemProperties.systemName,
            static_cast<unsigned int>(systemProperties.vendorId),
            static_cast<unsigned int>(systemProperties.graphicsProperties.maxSwapchainImageWidth),
            static_cast<unsigned int>(systemProperties.graphicsProperties.maxSwapchainImageHeight),
            static_cast<unsigned int>(systemProperties.graphicsProperties.maxLayerCount),
            systemProperties.trackingProperties.orientationTracking ? "YES" : "NO",
            systemProperties.trackingProperties.positionTracking ? "YES" : "NO",
            static_cast<int>(viewConfigResult),
            static_cast<unsigned int>(viewConfigCount),
            primaryStereoSupported ? "YES" : "NO",
            static_cast<long>(
                InterlockedCompareExchange(
                    &gOpenXRSystemUnavailableFailures,
                    0,
                    0)));
        KAI_Log("[OPENXR-EXTENSIONS] Backend=%s D3D11ExtensionAvailable=%s D3D11ExtensionEnabled=%s ExtensionName=%s PoseSession=NOT_STARTED FallbackToStub=YES",
            kOpenXRBackendName,
            gOpenXRD3D11ExtensionAvailable ? "YES" : "NO",
            gOpenXRD3D11ExtensionEnabled ? "YES" : "NO",
            XR_KHR_D3D11_ENABLE_EXTENSION_NAME);
        if (gOpenXRD3D11ExtensionEnabled)
            LogOpenXRD3D11GraphicsRequirements(gOpenXRInstance, systemId);
        else
            KAI_Log("[OPENXR-D3D11] Requirements=SKIPPED Backend=%s Reason=XR_KHR_D3D11_enable_NOT_AVAILABLE PoseSession=NOT_STARTED FallbackToStub=YES",
                kOpenXRBackendName);
        if (primaryStereoSupported)
        {
            LogOpenXRPrimaryStereoViewConfiguration(gOpenXRInstance, systemId);
            SelectOpenXREnvironmentBlendMode(gOpenXRInstance, systemId);
        }
        else
            KAI_Log("[OPENXR-STEREO-VIEW-CONFIG] Backend=%s Skipped=YES Reason=PRIMARY_STEREO_NOT_SUPPORTED PoseSession=NOT_STARTED FallbackToStub=YES",
                kOpenXRBackendName);
        InterlockedExchange(&gOpenXRInitializeBusy, 0);
        return true;
    }

    bool RetryInitializeOpenXRInstanceSystemProbeIfNeeded(bool force)
    {
        if (gOpenXRInstance != XR_NULL_HANDLE &&
            gOpenXRSystemId != XR_NULL_SYSTEM_ID)
            return true;

        const ULONGLONG now = GetTickCount64();
        if (!force &&
            gLastOpenXRInitializeAttemptMs &&
            now - gLastOpenXRInitializeAttemptMs < kOpenXRSystemRetryIntervalMs)
            return false;

        gLastOpenXRInitializeAttemptMs = now;
        return InitializeOpenXRInstanceSystemProbe();
    }

    void ShutdownOpenXRInstanceSystemProbe()
    {
        InterlockedExchange(&gOpenXRSessionCreateBusy, 0);
        InterlockedExchange(&gOpenXRProjectionSubmissionPaused, 1);
        PollOpenXREvents();
        if (IsOpenXRSessionBegun() &&
            gOpenXRSessionState != XR_SESSION_STATE_STOPPING)
        {
            RequestOpenXRSessionExitIfBegun("DLL_SHUTDOWN_DEFER_DESTROY");
            for (int attempt = 0;
                attempt < 20 && IsOpenXRSessionBegun();
                ++attempt)
            {
                Sleep(50);
                PollOpenXREvents();
            }
        }
        EndOpenXRSessionIfBegun("DLL_SHUTDOWN");

        if (IsOpenXRSessionBegun())
        {
            KAI_Log("[OPENXR-SHUTDOWN] DeferredDestroy=YES Reason=SESSION_STILL_BEGUN_OR_NOT_STOPPING Session=%p LastSessionState=%d(%s) FrameWaits=%ld FrameBegins=%ld FrameEnds=%ld ProjectionSubmissionPaused=YES DestroySwapchains=NO DestroySpaces=NO DestroySession=NO DestroyInstance=NO AvoidFocusedSessionTeardownCrash=YES HeadsetAgnostic=YES",
                gOpenXRSession,
                static_cast<int>(gOpenXRSessionState),
                SessionStateName(gOpenXRSessionState),
                static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameWaits, 0, 0)),
                static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameBegins, 0, 0)),
                static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameEnds, 0, 0)));
            return;
        }

        DestroyOpenXRColorSwapchains("DLL_SHUTDOWN");
        DestroyOpenXRBridgeResources("DLL_SHUTDOWN");
        ReleaseOpenXRGameFrameBlitResources();

        if (gOpenXRStageSpace != XR_NULL_HANDLE)
        {
            XrSpace space = gOpenXRStageSpace;
            gOpenXRStageSpace = XR_NULL_HANDLE;
            const XrResult result = xrDestroySpace(space);
            KAI_Log("[OPENXR-REFERENCE-SPACE] Shutdown Type=STAGE Result=%d Success=%s",
                static_cast<int>(result),
                XR_SUCCEEDED(result) ? "YES" : "NO");
        }

        if (gOpenXRLocalSpace != XR_NULL_HANDLE)
        {
            XrSpace space = gOpenXRLocalSpace;
            gOpenXRLocalSpace = XR_NULL_HANDLE;
            const XrResult result = xrDestroySpace(space);
            KAI_Log("[OPENXR-REFERENCE-SPACE] Shutdown Type=LOCAL Result=%d Success=%s",
                static_cast<int>(result),
                XR_SUCCEEDED(result) ? "YES" : "NO");
        }

        if (gOpenXRSession != XR_NULL_HANDLE)
        {
            XrSession session = gOpenXRSession;
            gOpenXRSession = XR_NULL_HANDLE;
            const XrResult result = xrDestroySession(session);
            KAI_Log("[OPENXR-SESSION] Shutdown Result=%d Success=%s SessionBegun=NO FrameWaits=%ld FrameBegins=%ld FrameEnds=%ld PoseLocate=NO",
                static_cast<int>(result),
                XR_SUCCEEDED(result) ? "YES" : "NO",
                static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameWaits, 0, 0)),
                static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameBegins, 0, 0)),
                static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameEnds, 0, 0)));
        }

        if (gGameD3D11DeviceForOpenXRSession)
        {
            gGameD3D11DeviceForOpenXRSession->Release();
            gGameD3D11DeviceForOpenXRSession = nullptr;
            KAI_Log("[OPENXR-SESSION] GameD3D11DeviceReference=RELEASED");
        }

        if (gOpenXRInstance == XR_NULL_HANDLE)
            return;

        XrInstance instance = gOpenXRInstance;
        gOpenXRInstance = XR_NULL_HANDLE;
        gOpenXRSystemId = XR_NULL_SYSTEM_ID;
        const XrResult result = xrDestroyInstance(instance);
        KAI_Log("[OPENXR-INSTANCE] Shutdown Result=%d Success=%s PoseSession=TRANSIENT_SINGLE_PROJECTION_LAYER_DIAGNOSTIC_RED_BLUE_RUNTIME_SWAPCHAIN_IMAGES_AFTER_LOCATE_VIEWS_WITH_IMMEDIATE_TEARDOWN BeginSessionDeferrals=%ld SingleFrameProbeAttempts=%ld SingleFrameProbeSuccesses=%ld SingleFrameProbeFailures=%ld SelectedSwapchainFormatValid=%s SelectedSwapchainFormat=%lld(%s) GameHDRLikely=%s GameMSAA=%s PlannedSwapchainSamples=%u SwapchainCreateAttempts=%ld SwapchainCreateFailures=%ld SwapchainImageEnumerations=%ld SwapchainImageFailures=%ld SwapchainLifecycleAttempts=%ld SwapchainLifecycleSuccesses=%ld SwapchainLifecycleFailures=%ld SwapchainLifecycleTimeouts=%ld SwapchainImageWriteAttempts=%ld SwapchainImageWriteSuccesses=%ld SwapchainImageWriteFailures=%ld SwapchainImageReadbackAttempts=%ld SwapchainImageReadbackSuccesses=%ld SwapchainImageReadbackFailures=%ld DiagnosticProbeCompleted=%s DiagnosticTeardowns=%ld KeepDiagnosticSessionAlive=%s FrameWaits=%ld FrameBegins=%ld FrameEnds=%ld FrameFailures=%ld ViewLocateAttempts=%ld ViewLocateSuccesses=%ld ViewLocateFailures=%ld ProjectionLayerAttempts=%ld ProjectionLayerSuccesses=%ld ProjectionLayerFailures=%ld EndSessionAttempts=%ld EndSessionFailures=%ld BridgeCreateAttempts=%ld BridgeCreateFailures=%ld BridgeClearCalls=%ld BridgeClearFailures=%ld BridgeReadbackAttempts=%ld BridgeReadbackSuccesses=%ld BridgeReadbackFailures=%ld BridgeEverReady=%s BridgeLiveAfterCleanup=%s",
            static_cast<int>(result),
            XR_SUCCEEDED(result) ? "YES" : "NO",
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBeginSessionDeferrals, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRTransientBeginEndHandshakeAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRTransientBeginEndHandshakeSuccesses, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRTransientBeginEndHandshakeFailures, 0, 0)),
            gOpenXRSelectedColorSwapchainFormatValid ? "YES" : "NO",
            static_cast<long long>(gOpenXRSelectedColorSwapchainFormat),
            DxgiFormatName(gOpenXRSelectedColorSwapchainFormat),
            gGameSwapChainHDRLikely ? "YES" : "NO",
            gGameSwapChainDescValid && gGameSwapChainSampleDesc.Count > 1 ? "YES" : "NO",
            static_cast<unsigned int>(gOpenXRPlannedSwapchainSamples),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainCreateAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainCreateFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainImageEnumerations, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainImageFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainAcquireReleaseProbeAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainAcquireReleaseProbeSuccesses, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainAcquireReleaseProbeFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainAcquireReleaseProbeTimeouts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainImageWriteProbeAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainImageWriteProbeSuccesses, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainImageWriteProbeFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainImageReadbackProbeAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainImageReadbackProbeSuccesses, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainImageReadbackProbeFailures, 0, 0)),
            InterlockedCompareExchange(
                &gOpenXRDiagnosticSessionProbeCompleted,
                0,
                0) != 0 ? "YES" : "NO",
            static_cast<long>(
                InterlockedCompareExchange(
                    &gOpenXRDiagnosticSessionTeardowns,
                    0,
                    0)),
            kOpenXRKeepDiagnosticSessionAlive ? "YES" : "NO",
            static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameWaits, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameBegins, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameEnds, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRViewLocateAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRViewLocateSuccesses, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRViewLocateFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRProjectionLayerAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRProjectionLayerSuccesses, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRProjectionLayerFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXREndSessionAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXREndSessionFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBridgeCreateAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBridgeCreateFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBridgeClearCalls, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBridgeClearFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBridgeReadbackAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBridgeReadbackSuccesses, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBridgeReadbackFailures, 0, 0)),
            gOpenXRBridgeResourcesEverReady ? "YES" : "NO",
            gOpenXRBridgeResourcesReady ? "YES" : "NO");
    }

    void ClearOpenXRBridgeTargetsOnPresent()
    {
        if (!gOpenXRBridgeResourcesReady)
            return;

        if (!gOpenXRBridgeImmediateContext ||
            !gOpenXRBridgeEyeRTVs[0] ||
            !gOpenXRBridgeEyeRTVs[1])
        {
            const LONG failureIndex =
                InterlockedIncrement(&gOpenXRBridgeClearFailures);
            if (failureIndex <= 4)
            {
                KAI_Log("[OPENXR-BRIDGE-CLEAR] Skipped=YES Reason=MISSING_CONTEXT_OR_RTV FailureIndex=%ld ImmediateContext=%p LeftRTV=%p RightRTV=%p BridgeReady=%s BeginSession=NO FrameWait=NO PoseLocate=NO Layers=0",
                    static_cast<long>(failureIndex),
                    gOpenXRBridgeImmediateContext,
                    gOpenXRBridgeEyeRTVs[0],
                    gOpenXRBridgeEyeRTVs[1],
                    gOpenXRBridgeResourcesReady ? "YES" : "NO");
            }
            return;
        }

        const LONG clearCall = InterlockedIncrement(&gOpenXRBridgeClearCalls);
        const float leftColor[4] = { 0.030f, 0.004f, 0.004f, 1.0f };
        const float rightColor[4] = { 0.004f, 0.006f, 0.030f, 1.0f };

        __try
        {
            gOpenXRBridgeImmediateContext->ClearRenderTargetView(
                gOpenXRBridgeEyeRTVs[0],
                leftColor);
            gOpenXRBridgeImmediateContext->ClearRenderTargetView(
                gOpenXRBridgeEyeRTVs[1],
                rightColor);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            const LONG failureIndex =
                InterlockedIncrement(&gOpenXRBridgeClearFailures);
            KAI_Log("[OPENXR-BRIDGE-CLEAR] Exception=YES ClearCall=%ld FailureIndex=%ld ImmediateContext=%p LeftRTV=%p RightRTV=%p BeginSession=NO FrameWait=NO PoseLocate=NO Layers=0",
                static_cast<long>(clearCall),
                static_cast<long>(failureIndex),
                gOpenXRBridgeImmediateContext,
                gOpenXRBridgeEyeRTVs[0],
                gOpenXRBridgeEyeRTVs[1]);
            return;
        }

        const LONG logIndex = InterlockedIncrement(&gOpenXRBridgeClearLogs);
        if (logIndex <= 8 || clearCall % 600 == 0)
        {
            KAI_Log("[OPENXR-BRIDGE-CLEAR] Clear=OK ClearCall=%ld LogIndex=%ld ImmediateContext=%p LeftRTV=%p RightRTV=%p Format=%lld(%s) Size=%ux%u Samples=%u Colors=LEFT_DIM_RED_RIGHT_DIM_BLUE WritesGameBackBuffer=NO SessionHeld=NO BeginSession=NO FrameWait=NO PoseLocate=NO Layers=0 HeadsetTakeoverAvoided=YES HeadsetAgnostic=YES",
                static_cast<long>(clearCall),
                static_cast<long>(logIndex),
                gOpenXRBridgeImmediateContext,
                gOpenXRBridgeEyeRTVs[0],
                gOpenXRBridgeEyeRTVs[1],
                static_cast<long long>(gOpenXRSelectedColorSwapchainFormat),
                DxgiFormatName(gOpenXRSelectedColorSwapchainFormat),
                static_cast<unsigned int>(gOpenXREyeRecommendedWidth),
                static_cast<unsigned int>(gOpenXREyeRecommendedHeight),
                static_cast<unsigned int>(gOpenXRPlannedSwapchainSamples));
        }

        if (clearCall > 8 && clearCall % 600 != 0)
            return;

        if (!gOpenXRBridgeReadbackTextures[0] ||
            !gOpenXRBridgeReadbackTextures[1])
        {
            const LONG failureIndex =
                InterlockedIncrement(&gOpenXRBridgeReadbackFailures);
            if (failureIndex <= 4)
            {
                KAI_Log("[OPENXR-BRIDGE-READBACK] Skipped=YES Reason=NO_STAGING_TEXTURE_OR_MSAA_REQUIRES_RESOLVE ClearCall=%ld FailureIndex=%ld LeftReadback=%p RightReadback=%p Samples=%u BeginSession=NO FrameWait=NO PoseLocate=NO Layers=0 HeadsetAgnostic=YES",
                    static_cast<long>(clearCall),
                    static_cast<long>(failureIndex),
                    gOpenXRBridgeReadbackTextures[0],
                    gOpenXRBridgeReadbackTextures[1],
                    static_cast<unsigned int>(gOpenXRPlannedSwapchainSamples));
            }
            return;
        }

        InterlockedIncrement(&gOpenXRBridgeReadbackAttempts);

        std::uint8_t pixelBytes[kOpenXRStereoEyeCount][4]{};
        HRESULT mapResults[kOpenXRStereoEyeCount]{ E_FAIL, E_FAIL };
        bool allReadbackOk = true;

        __try
        {
            D3D11_BOX sourceBox{};
            sourceBox.left = 0;
            sourceBox.top = 0;
            sourceBox.front = 0;
            sourceBox.right = 1;
            sourceBox.bottom = 1;
            sourceBox.back = 1;

            for (std::uint32_t eye = 0; eye < kOpenXRStereoEyeCount; ++eye)
            {
                gOpenXRBridgeImmediateContext->CopySubresourceRegion(
                    gOpenXRBridgeReadbackTextures[eye],
                    0,
                    0,
                    0,
                    0,
                    gOpenXRBridgeEyeTextures[eye],
                    0,
                    &sourceBox);

                D3D11_MAPPED_SUBRESOURCE mapped{};
                mapResults[eye] =
                    gOpenXRBridgeImmediateContext->Map(
                        gOpenXRBridgeReadbackTextures[eye],
                        0,
                        D3D11_MAP_READ,
                        0,
                        &mapped);
                if (SUCCEEDED(mapResults[eye]) && mapped.pData)
                {
                    const std::uint8_t* pixel =
                        static_cast<const std::uint8_t*>(mapped.pData);
                    pixelBytes[eye][0] = pixel[0];
                    pixelBytes[eye][1] = pixel[1];
                    pixelBytes[eye][2] = pixel[2];
                    pixelBytes[eye][3] = pixel[3];
                    gOpenXRBridgeImmediateContext->Unmap(
                        gOpenXRBridgeReadbackTextures[eye],
                        0);
                }
                else
                {
                    allReadbackOk = false;
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            allReadbackOk = false;
        }

        if (allReadbackOk)
            InterlockedIncrement(&gOpenXRBridgeReadbackSuccesses);
        else
            InterlockedIncrement(&gOpenXRBridgeReadbackFailures);

        const LONG readbackLog =
            InterlockedIncrement(&gOpenXRBridgeReadbackLogs);
        if (readbackLog <= 12)
        {
            KAI_Log("[OPENXR-BRIDGE-READBACK] Result=%s ClearCall=%ld ReadbackLog=%ld LeftRGBA8=(%u,%u,%u,%u) RightRGBA8=(%u,%u,%u,%u) LeftMapResult=0x%08lX RightMapResult=0x%08lX Format=%lld(%s) Source=OFFSCREEN_BRIDGE_CLEAR ExpectedLeft=LOW_RED ExpectedRight=LOW_BLUE WritesGameBackBuffer=NO SessionHeld=NO BeginSession=NO FrameWait=NO PoseLocate=NO Layers=0 HeadsetAgnostic=YES",
                allReadbackOk ? "OK" : "FAILED",
                static_cast<long>(clearCall),
                static_cast<long>(readbackLog),
                static_cast<unsigned int>(pixelBytes[0][0]),
                static_cast<unsigned int>(pixelBytes[0][1]),
                static_cast<unsigned int>(pixelBytes[0][2]),
                static_cast<unsigned int>(pixelBytes[0][3]),
                static_cast<unsigned int>(pixelBytes[1][0]),
                static_cast<unsigned int>(pixelBytes[1][1]),
                static_cast<unsigned int>(pixelBytes[1][2]),
                static_cast<unsigned int>(pixelBytes[1][3]),
                static_cast<unsigned long>(mapResults[0]),
                static_cast<unsigned long>(mapResults[1]),
                static_cast<long long>(gOpenXRSelectedColorSwapchainFormat),
                DxgiFormatName(gOpenXRSelectedColorSwapchainFormat));
        }
    }

    HRESULT STDMETHODCALLTYPE HookSwapChainPresent(
        IDXGISwapChain* swapChain,
        UINT syncInterval,
        UINT flags)
    {
        InterlockedIncrement(&gGameD3D11PresentCalls);
        LogGameD3D11DeviceFromSwapChain(swapChain);
        if (kOpenXRKeepDiagnosticSessionAlive &&
            gOpenXRSession != XR_NULL_HANDLE &&
            gOpenXRColorSwapchainsReady &&
            InterlockedCompareExchange(
                &gOpenXRProjectionSubmissionPaused,
                0,
                0) == 0 &&
            (kOpenXRSubmitProjectionFramesUntilShutdown ||
                InterlockedCompareExchange(&gOpenXRFrameEnds, 0, 0) <
                    kOpenXRHeldDiagnosticProjectionFrameTarget))
        {
            ProbeOpenXRTransientSingleEmptyFrameIfReady(swapChain);
        }
        ClearOpenXRBridgeTargetsOnPresent();

        if (gOriginalPresent)
            return gOriginalPresent(swapChain, syncInterval, flags);
        return DXGI_ERROR_INVALID_CALL;
    }

    LRESULT CALLBACK DummyD3D11WindowProc(
        HWND window,
        UINT message,
        WPARAM wParam,
        LPARAM lParam)
    {
        return DefWindowProcW(window, message, wParam, lParam);
    }

    bool InstallGameD3D11SwapChainProbeHook()
    {
        HINSTANCE instanceHandle =
            reinterpret_cast<HINSTANCE>(GetModuleHandleW(nullptr));
        const wchar_t* className = L"P5R_VR_D3D11_SWAPCHAIN_PROBE_WINDOW";

        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.lpfnWndProc = DummyD3D11WindowProc;
        windowClass.hInstance = instanceHandle;
        windowClass.lpszClassName = className;
        ATOM classAtom = RegisterClassExW(&windowClass);
        const DWORD registerError = classAtom ? 0 : GetLastError();
        if (!classAtom && registerError != ERROR_CLASS_ALREADY_EXISTS)
        {
            KAI_Log("[D3D11-SWAPCHAIN-PROBE-HOOK] Install=FAILED Stage=RegisterClassExW GLE=%lu Mutation=NO PoseSession=NOT_STARTED FallbackToStub=YES",
                registerError);
            return false;
        }

        HWND window = CreateWindowExW(
            0,
            className,
            L"P5R_VR_D3D11_SWAPCHAIN_PROBE",
            WS_OVERLAPPEDWINDOW,
            0,
            0,
            16,
            16,
            nullptr,
            nullptr,
            instanceHandle,
            nullptr);
        if (!window)
        {
            const DWORD error = GetLastError();
            KAI_Log("[D3D11-SWAPCHAIN-PROBE-HOOK] Install=FAILED Stage=CreateWindowExW GLE=%lu Mutation=NO PoseSession=NOT_STARTED FallbackToStub=YES",
                error);
            if (classAtom)
                UnregisterClassW(className, instanceHandle);
            return false;
        }

        DXGI_SWAP_CHAIN_DESC swapChainDesc{};
        swapChainDesc.BufferCount = 1;
        swapChainDesc.BufferDesc.Width = 16;
        swapChainDesc.BufferDesc.Height = 16;
        swapChainDesc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        swapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        swapChainDesc.OutputWindow = window;
        swapChainDesc.SampleDesc.Count = 1;
        swapChainDesc.Windowed = TRUE;
        swapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

        const D3D_FEATURE_LEVEL featureLevels[]{
            D3D_FEATURE_LEVEL_11_1,
            D3D_FEATURE_LEVEL_11_0,
            D3D_FEATURE_LEVEL_10_1,
            D3D_FEATURE_LEVEL_10_0
        };
        D3D_FEATURE_LEVEL createdFeatureLevel =
            static_cast<D3D_FEATURE_LEVEL>(0);
        IDXGISwapChain* dummySwapChain = nullptr;
        ID3D11Device* dummyDevice = nullptr;
        ID3D11DeviceContext* dummyContext = nullptr;
        HRESULT createHr =
            D3D11CreateDeviceAndSwapChain(
                nullptr,
                D3D_DRIVER_TYPE_HARDWARE,
                nullptr,
                0,
                featureLevels,
                static_cast<UINT>(sizeof(featureLevels) / sizeof(featureLevels[0])),
                D3D11_SDK_VERSION,
                &swapChainDesc,
                &dummySwapChain,
                &dummyDevice,
                &createdFeatureLevel,
                &dummyContext);

        if (FAILED(createHr) || !dummySwapChain)
        {
            KAI_Log("[D3D11-SWAPCHAIN-PROBE-HOOK] Install=FAILED Stage=D3D11CreateDeviceAndSwapChain HResult=0x%08lX Mutation=NO PoseSession=NOT_STARTED FallbackToStub=YES",
                static_cast<unsigned long>(createHr));
            if (dummyContext)
                dummyContext->Release();
            if (dummyDevice)
                dummyDevice->Release();
            DestroyWindow(window);
            if (classAtom)
                UnregisterClassW(className, instanceHandle);
            return false;
        }

        void** vtable = *reinterpret_cast<void***>(dummySwapChain);
        void* present = vtable ? vtable[8] : nullptr;
        MH_STATUS hookStatus =
            present
                ? MH_CreateHook(
                    present,
                    reinterpret_cast<void*>(&HookSwapChainPresent),
                    reinterpret_cast<void**>(&gOriginalPresent))
                : MH_ERROR_FUNCTION_NOT_FOUND;
        if (hookStatus == MH_ERROR_ALREADY_CREATED)
            hookStatus = MH_OK;
        const MH_STATUS enableStatus =
            hookStatus == MH_OK ? MH_EnableHook(present) : hookStatus;
        const bool ok = hookStatus == MH_OK && enableStatus == MH_OK;

        KAI_Log("[D3D11-SWAPCHAIN-PROBE-HOOK] Install=%s Present=%p DummyFeatureLevel=0x%X(%s) HookStatus=%d EnableStatus=%d Mutation=NO DeviceDiscovery=YES AdapterMatchRequiredBeforeOpenXRSession=YES HeadsetAgnostic=YES PoseSession=NOT_STARTED FallbackToStub=YES",
            ok ? "OK" : "FAILED",
            present,
            static_cast<unsigned int>(createdFeatureLevel),
            FeatureLevelName(createdFeatureLevel),
            static_cast<int>(hookStatus),
            static_cast<int>(enableStatus));

        dummySwapChain->Release();
        if (dummyContext)
            dummyContext->Release();
        if (dummyDevice)
            dummyDevice->Release();
        DestroyWindow(window);
        if (classAtom)
            UnregisterClassW(className, instanceHandle);
        return ok;
    }

    uintptr_t ModuleImageSize(HMODULE module)
    {
        if (!module)
            return 0;

        const auto* dos =
            reinterpret_cast<const IMAGE_DOS_HEADER*>(module);
        IMAGE_DOS_HEADER dosHeader{};
        if (!SafeReadBytes(dos, &dosHeader, sizeof(dosHeader)) ||
            dosHeader.e_magic != IMAGE_DOS_SIGNATURE)
        {
            return 0;
        }

        const auto* nt =
            reinterpret_cast<const IMAGE_NT_HEADERS*>(
                reinterpret_cast<uintptr_t>(module) + dosHeader.e_lfanew);
        IMAGE_NT_HEADERS ntHeaders{};
        if (!SafeReadBytes(nt, &ntHeaders, sizeof(ntHeaders)) ||
            ntHeaders.Signature != IMAGE_NT_SIGNATURE)
        {
            return 0;
        }

        return ntHeaders.OptionalHeader.SizeOfImage;
    }

    const char* SimYawPhaseName(LONG phase)
    {
        switch (phase)
        {
        case 0:
            return "WARMUP_BASELINE";
        case 1:
            return "TOP_LEVEL_COORDINATOR_REAL_HEADSET_POSE";
        default:
            return "UNKNOWN";
        }
    }

    float SmoothStep01(float value)
    {
        value = (std::max)(0.0f, (std::min)(value, 1.0f));
        return value * value * (3.0f - 2.0f * value);
    }

    void SetLocalTranslation(float out[3], float x, float y, float z, float scale)
    {
        out[0] = x * scale;
        out[1] = y * scale;
        out[2] = z * scale;
    }

    float DegreesToRadians(float degrees)
    {
        return degrees * (kPi / 180.0f);
    }

    float OscillateByPeriod(
        DWORD activeMs,
        DWORD periodMs,
        float amplitude,
        float phaseOffsetRadians)
    {
        const DWORD safePeriodMs = periodMs ? periodMs : 1;
        const float cycle =
            static_cast<float>(activeMs % safePeriodMs) /
            static_cast<float>(safePeriodMs);
        return sinf(cycle * 2.0f * kPi + phaseOffsetRadians) * amplitude;
    }

    SimYawTiming GetSimYawTiming()
    {
        if (!gSimYawStartMs)
            gSimYawStartMs = GetTickCount64();

        const ULONGLONG now = GetTickCount64();
        const ULONGLONG elapsed64 =
            now >= gSimYawStartMs ? now - gSimYawStartMs : 0;
        const DWORD elapsed = elapsed64 > 0xFFFFFFFFULL
            ? 0xFFFFFFFFUL
            : static_cast<DWORD>(elapsed64);

        SimYawTiming timing{};
        timing.elapsedMs = elapsed;
        if (elapsed < kSimWarmupMs)
            return timing;

        timing.phase = 1;
        timing.activeMs = elapsed - kSimWarmupMs;
        return timing;
    }

    HeadsetPose BuildNoValidHeadsetPose(const SimYawTiming& timing)
    {
        (void)timing;
        HeadsetPose pose{};
        pose.valid = false;
        return pose;
    }

    PoseProviderSample AcquireHeadsetPoseSample()
    {
        PoseProviderSample sample{};
        sample.sampleId = InterlockedIncrement(&gPoseProviderSamples);
        sample.timing = GetSimYawTiming();

        HeadsetPose openXRPose{};
        if (sample.timing.phase >= 1 && TryReadOpenXRHeadPose(openXRPose))
        {
            sample.pose = openXRPose;
            sample.backendName = kOpenXRHeadPoseBackendName;
            sample.realPoseBackend = true;
            sample.sharedMemoryConnected = gSharedPoseView != nullptr;
            sample.fallbackToStub = false;
        }
        else
        {
            HeadsetPose sharedPose{};
            if (sample.timing.phase >= 1 && TryReadSharedMemoryPose(sharedPose))
            {
                sample.pose = sharedPose;
                sample.backendName = kSharedPoseBackendName;
                sample.realPoseBackend = true;
                sample.sharedMemoryConnected = true;
                sample.fallbackToStub = false;
            }
            else
            {
                sample.pose = BuildNoValidHeadsetPose(sample.timing);
                sample.sharedMemoryConnected = gSharedPoseView != nullptr;
                sample.fallbackToStub = true;
                InterlockedIncrement(&gSharedPoseFallbackSamples);
            }
        }

        sample.valid = sample.pose.valid;
        if (!sample.valid)
            InterlockedIncrement(&gPoseProviderFailures);
        return sample;
    }

    void LogInteractionPhaseTransition(const PoseProviderSample& sample)
    {
        const SimYawTiming& timing = sample.timing;
        const LONG previous = InterlockedExchange(&gLastPhase, timing.phase);
        if (previous == timing.phase)
            return;

        KAI_Log("[INTERACTION-PHASE-BEGIN] >>> PHASE %ld/1: %s | PoseProvider=%s PoseBackend=%s ProviderInterface=YES RealPoseBackend=%s SharedMemoryConnected=%s NativeCameraWhenNoValidHeadsetPose=%s SampleId=%ld PoseValid=%s AppliedYaw=%.3f AppliedPitch=%.3f AppliedRoll=%.3f SourceYawScope=entire-0x17B160-coordinator-call LocalTranslation=(%.3f %.3f %.3f) SimulatedCameraMovement=DISABLED MatrixAYaw=0%% TargetedLifecycleSnapshot=NO ForcedDirtyMask=0x000 GimbalLockMitigation=normalized-quaternion-composition <<<",
            static_cast<long>(timing.phase),
            SimYawPhaseName(timing.phase),
            sample.providerName,
            sample.backendName,
            sample.realPoseBackend ? "YES" : "NO",
            sample.sharedMemoryConnected ? "YES" : "NO",
            sample.fallbackToStub ? "YES" : "NO",
            static_cast<long>(sample.sampleId),
            sample.valid ? "YES" : "NO",
            timing.yawDegrees,
            timing.pitchDegrees,
            timing.rollDegrees,
            timing.localTranslation[0],
            timing.localTranslation[1],
            timing.localTranslation[2]);
    }

    Quaternion MakeAxisAngleQuaternion(float x, float y, float z, float radians)
    {
        const float half = radians * 0.5f;
        const float s = sinf(half);
        Quaternion q{};
        q.x = x * s;
        q.y = y * s;
        q.z = z * s;
        q.w = cosf(half);
        return q;
    }

    Quaternion MultiplyQuaternions(const Quaternion& a, const Quaternion& b)
    {
        Quaternion q{};
        q.x = a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y;
        q.y = a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x;
        q.z = a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w;
        q.w = a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z;
        return q;
    }

    bool NormalizeQuaternion(Quaternion& q)
    {
        const float lengthSquared =
            q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
        if (!IsFiniteFloat(lengthSquared) || lengthSquared < 0.000001f)
            return false;

        const float inverseLength = 1.0f / sqrtf(lengthSquared);
        q.x *= inverseLength;
        q.y *= inverseLength;
        q.z *= inverseLength;
        q.w *= inverseLength;
        return
            IsFiniteFloat(q.x) &&
            IsFiniteFloat(q.y) &&
            IsFiniteFloat(q.z) &&
            IsFiniteFloat(q.w);
    }

    bool BuildPoseRotationMatrix(const HeadsetPose& pose, float matrix[9])
    {
        if (!matrix)
            return false;

        Quaternion combined{};
        if (pose.useOrientationQuaternion)
        {
            combined.x = pose.orientationQuaternion[0];
            combined.y = pose.orientationQuaternion[1];
            combined.z = pose.orientationQuaternion[2];
            combined.w = pose.orientationQuaternion[3];
        }
        else
        {
            Quaternion yaw =
                MakeAxisAngleQuaternion(0.0f, -1.0f, 0.0f, pose.yawRadians);
            Quaternion pitch =
                MakeAxisAngleQuaternion(1.0f, 0.0f, 0.0f, pose.pitchRadians);
            Quaternion roll =
                MakeAxisAngleQuaternion(0.0f, 0.0f, 1.0f, pose.rollRadians);
            combined = MultiplyQuaternions(
                MultiplyQuaternions(yaw, pitch),
                roll);
        }
        if (!NormalizeQuaternion(combined))
            return false;

        const float xx = combined.x * combined.x;
        const float yy = combined.y * combined.y;
        const float zz = combined.z * combined.z;
        const float xy = combined.x * combined.y;
        const float xz = combined.x * combined.z;
        const float yz = combined.y * combined.z;
        const float xw = combined.x * combined.w;
        const float yw = combined.y * combined.w;
        const float zw = combined.z * combined.w;

        matrix[0] = 1.0f - 2.0f * (yy + zz);
        matrix[1] = 2.0f * (xy - zw);
        matrix[2] = 2.0f * (xz + yw);
        matrix[3] = 2.0f * (xy + zw);
        matrix[4] = 1.0f - 2.0f * (xx + zz);
        matrix[5] = 2.0f * (yz - xw);
        matrix[6] = 2.0f * (xz - yw);
        matrix[7] = 2.0f * (yz + xw);
        matrix[8] = 1.0f - 2.0f * (xx + yy);

        for (int index = 0; index < 9; ++index)
        {
            if (!IsFiniteFloat(matrix[index]))
                return false;
        }

        return true;
    }

    bool BuildPoseAdjustedSourceViewMatrix(
        const float before[16],
        const HeadsetPose& pose,
        float after[16],
        float cameraWorldPosition[3])
    {
        if (!before || !after || !cameraWorldPosition || !pose.valid)
            return false;

        if (!IsFiniteFloat(pose.yawRadians) ||
            !IsFiniteFloat(pose.pitchRadians) ||
            !IsFiniteFloat(pose.rollRadians) ||
            (pose.useOrientationQuaternion &&
                !IsFiniteVector(pose.orientationQuaternion, 4)) ||
            !IsFiniteFloat(pose.localTranslation[0]) ||
            !IsFiniteFloat(pose.localTranslation[1]) ||
            !IsFiniteFloat(pose.localTranslation[2]) ||
            !IsFiniteFloat(GetCameraStartLocalZOffset()))
        {
            return false;
        }

        for (int index = 0; index < 16; ++index)
        {
            if (!IsFiniteFloat(before[index]))
                return false;
        }

        memcpy(after, before, sizeof(float) * 16);

        const float a = before[0];
        const float b = before[1];
        const float c0 = before[2];
        const float d = before[4];
        const float e = before[5];
        const float f = before[6];
        const float g = before[8];
        const float h = before[9];
        const float i = before[10];
        const float determinant =
            a * (e * i - f * h) -
            b * (d * i - f * g) +
            c0 * (d * h - e * g);
        if (!IsFiniteFloat(determinant) || fabsf(determinant) < 0.000001f)
            return false;

        const float inverseDeterminant = 1.0f / determinant;
        const float inverse[9] = {
            (e * i - f * h) * inverseDeterminant,
            (c0 * h - b * i) * inverseDeterminant,
            (b * f - c0 * e) * inverseDeterminant,
            (f * g - d * i) * inverseDeterminant,
            (a * i - c0 * g) * inverseDeterminant,
            (c0 * d - a * f) * inverseDeterminant,
            (d * h - e * g) * inverseDeterminant,
            (b * g - a * h) * inverseDeterminant,
            (a * e - b * d) * inverseDeterminant,
        };

        const float tx = before[12];
        const float ty = before[13];
        const float tz = before[14];
        cameraWorldPosition[0] =
            -(tx * inverse[0] + ty * inverse[3] + tz * inverse[6]);
        cameraWorldPosition[1] =
            -(tx * inverse[1] + ty * inverse[4] + tz * inverse[7]);
        cameraWorldPosition[2] =
            -(tx * inverse[2] + ty * inverse[5] + tz * inverse[8]);

        float poseRotation[9]{};
        if (!BuildPoseRotationMatrix(pose, poseRotation))
            return false;

        float rotated[16]{};
        memcpy(rotated, after, sizeof(rotated));
        for (int row = 0; row < 3; ++row)
        {
            const float x = before[row * 4 + 0];
            const float y = before[row * 4 + 1];
            const float z = before[row * 4 + 2];
            rotated[row * 4 + 0] =
                x * poseRotation[0] +
                y * poseRotation[3] +
                z * poseRotation[6];
            rotated[row * 4 + 1] =
                x * poseRotation[1] +
                y * poseRotation[4] +
                z * poseRotation[7];
            rotated[row * 4 + 2] =
                x * poseRotation[2] +
                y * poseRotation[5] +
                z * poseRotation[8];
        }
        memcpy(after, rotated, sizeof(rotated));

        const float adjustedA = after[0];
        const float adjustedB = after[1];
        const float adjustedC = after[2];
        const float adjustedD = after[4];
        const float adjustedE = after[5];
        const float adjustedF = after[6];
        const float adjustedG = after[8];
        const float adjustedH = after[9];
        const float adjustedI = after[10];
        const float adjustedDeterminant =
            adjustedA * (adjustedE * adjustedI - adjustedF * adjustedH) -
            adjustedB * (adjustedD * adjustedI - adjustedF * adjustedG) +
            adjustedC * (adjustedD * adjustedH - adjustedE * adjustedG);
        if (!IsFiniteFloat(adjustedDeterminant) ||
            fabsf(adjustedDeterminant) < 0.000001f)
        {
            return false;
        }

        const float effectiveLocalTranslation[3]{
            pose.localTranslation[0],
            pose.localTranslation[1],
            pose.localTranslation[2] + GetCameraStartLocalZOffset()
        };

        cameraWorldPosition[0] +=
            effectiveLocalTranslation[0] * inverse[0] +
            effectiveLocalTranslation[1] * inverse[3] +
            effectiveLocalTranslation[2] * inverse[6];
        cameraWorldPosition[1] +=
            effectiveLocalTranslation[0] * inverse[1] +
            effectiveLocalTranslation[1] * inverse[4] +
            effectiveLocalTranslation[2] * inverse[7];
        cameraWorldPosition[2] +=
            effectiveLocalTranslation[0] * inverse[2] +
            effectiveLocalTranslation[1] * inverse[5] +
            effectiveLocalTranslation[2] * inverse[8];

        for (int column = 0; column < 3; ++column)
        {
            after[12 + column] =
                -(cameraWorldPosition[0] * after[column] +
                  cameraWorldPosition[1] * after[4 + column] +
                  cameraWorldPosition[2] * after[8 + column]);
        }

        for (int index = 0; index < 16; ++index)
        {
            if (!IsFiniteFloat(after[index]))
                return false;
        }

        return true;
    }

    void __fastcall HookSceneListCoordinator()
    {
        const LONG callIndex = InterlockedIncrement(&gCoordinatorCalls);
        const PoseProviderSample poseSample = AcquireHeadsetPoseSample();
        const SimYawTiming& timing = poseSample.timing;
        const HeadsetPose& pose = poseSample.pose;
        LogInteractionPhaseTransition(poseSample);

        CoordinatorYawMutation mutations[kUpstreamCameraManagerCount]{};
        const bool orientationRequested =
            pose.useOrientationQuaternion
                ? fabsf(pose.orientationQuaternion[0]) >= 0.000001f ||
                    fabsf(pose.orientationQuaternion[1]) >= 0.000001f ||
                    fabsf(pose.orientationQuaternion[2]) >= 0.000001f ||
                    fabsf(pose.orientationQuaternion[3] - 1.0f) >= 0.000001f
                : fabsf(pose.yawRadians) >= 0.000001f ||
                    fabsf(pose.pitchRadians) >= 0.000001f ||
                    fabsf(pose.rollRadians) >= 0.000001f;
        const float cameraStartLocalZOffset = GetCameraStartLocalZOffset();
        const bool poseRequested =
            poseSample.valid &&
            timing.phase >= 1 &&
            (orientationRequested ||
                fabsf(pose.localTranslation[0]) >= 0.000001f ||
                fabsf(pose.localTranslation[1]) >= 0.000001f ||
                fabsf(pose.localTranslation[2]) >= 0.000001f ||
                fabsf(cameraStartLocalZOffset) >= 0.000001f);
        const bool ownsYawMutation =
            poseRequested &&
            InterlockedCompareExchange(&gCoordinatorYawBusy, 1, 0) == 0;

        if (ownsYawMutation)
        {
            const uintptr_t exeBase =
                reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
            const uintptr_t managerSlots =
                exeBase +
                kSceneListTopLevelFrameStateOffset +
                kUpstreamCameraManagerSlotsOffset;

            for (int slot = 0; slot < kUpstreamCameraManagerCount; ++slot)
            {
                CoordinatorYawMutation& mutation = mutations[slot];
                mutation.managerSlot = slot;

                uintptr_t managerValue = 0;
                uintptr_t sourceValue = 0;
                const bool managerRead =
                    exeBase &&
                    SafeReadBytes(
                        reinterpret_cast<void*>(
                            managerSlots +
                            static_cast<uintptr_t>(slot) * sizeof(uintptr_t)),
                        &managerValue,
                        sizeof(managerValue));
                mutation.manager = reinterpret_cast<void*>(managerValue);

                const bool sourceRead =
                    managerRead &&
                    managerValue &&
                    SafeReadBytes(
                        reinterpret_cast<void*>(
                            managerValue +
                            kUpstreamWholeCameraManagerSourcePointerOffset),
                        &sourceValue,
                        sizeof(sourceValue));
                mutation.source = reinterpret_cast<void*>(sourceValue);
                mutation.matrixAddress =
                    sourceRead && sourceValue
                        ? reinterpret_cast<void*>(
                            sourceValue +
                            kActiveCameraBuilderSourceMatrixOffset)
                        : nullptr;
                if (!mutation.matrixAddress)
                    continue;

                bool duplicateMatrix = false;
                for (int prior = 0; prior < slot; ++prior)
                {
                    if (mutations[prior].written &&
                        mutations[prior].matrixAddress == mutation.matrixAddress)
                    {
                        duplicateMatrix = true;
                        break;
                    }
                }
                if (duplicateMatrix)
                    continue;

                const bool nativeRead =
                    SafeReadBytes(
                        mutation.matrixAddress,
                        mutation.native,
                        sizeof(mutation.native));
                const bool yawBuilt =
                    nativeRead &&
                    BuildPoseAdjustedSourceViewMatrix(
                        mutation.native,
                        pose,
                        mutation.yawed,
                        mutation.cameraWorldPosition);
                mutation.written =
                    yawBuilt &&
                    TryCopyWritableBytes(
                        mutation.matrixAddress,
                        mutation.yawed,
                        sizeof(mutation.yawed));

                if (mutation.written)
                    InterlockedIncrement(&gCoordinatorYawWrites);
                else
                    InterlockedIncrement(&gCoordinatorYawFailures);
            }
        }

        if (gOriginalSceneListCoordinator)
            gOriginalSceneListCoordinator();

        if (ownsYawMutation)
        {
            for (int slot = 0; slot < kUpstreamCameraManagerCount; ++slot)
            {
                CoordinatorYawMutation& mutation = mutations[slot];
                if (!mutation.written)
                    continue;

                float current[16]{};
                const bool currentRead =
                    SafeReadBytes(
                        mutation.matrixAddress,
                        current,
                        sizeof(current));
                if (currentRead &&
                    memcmp(current, mutation.yawed, sizeof(current)) == 0)
                {
                    mutation.restored =
                        TryCopyWritableBytes(
                            mutation.matrixAddress,
                            mutation.native,
                            sizeof(mutation.native));
                    if (mutation.restored)
                        InterlockedIncrement(&gCoordinatorYawRestores);
                    else
                        InterlockedIncrement(&gCoordinatorYawFailures);
                }
                else if (currentRead)
                {
                    mutation.superseded = true;
                    InterlockedIncrement(&gCoordinatorYawSuperseded);
                }
                else
                {
                    InterlockedIncrement(&gCoordinatorYawFailures);
                }
            }

            const LONG poseBucket =
                timing.phase * 100000 +
                static_cast<LONG>((timing.activeMs / 1000) % 120);
            const LONG previousBucket =
                InterlockedExchange(&gCoordinatorYawLastBucket, poseBucket);
            if (previousBucket != poseBucket)
            {
                for (int slot = 0; slot < kUpstreamCameraManagerCount; ++slot)
                {
                    const CoordinatorYawMutation& mutation = mutations[slot];
                    if (!mutation.written)
                        continue;

                    const LONG logIndex =
                        InterlockedIncrement(&gCoordinatorYawLogs);
                    const float cameraStartLocalZOffset =
                        GetCameraStartLocalZOffset();
                    KAI_Log("[TOP-LEVEL-CAMERA-COORDINATOR-POSE] #%ld CoordinatorCall=%ld Thread=%lu Phase=%s(%ld) ManagerSlot=%d PoseProvider=%s PoseBackend=%s ProviderInterface=YES RealPoseBackend=%s SharedMemoryConnected=%s NativeCameraWhenNoValidHeadsetPose=%s SimulatedCameraMovement=DISABLED SampleId=%ld PoseValid=%s QuaternionPose=%s PoseQ=(%.6f %.6f %.6f %.6f) TimingYaw=%.3f AppliedYaw=%.3f AppliedPitch=%.3f AppliedRoll=%.3f HasRawOpenXRTrackingDeltaMeters=%s RawOpenXRTrackingDeltaMeters=(%.6f %.6f %.6f) YawAwareScaledOpenXRTrackingTranslation=(%.6f %.6f %.6f) CameraStartLocalZOffset=%.3f EffectiveCameraBasisTranslation=(%.6f %.6f %.6f) Coordinator=Persona5Royal.exe+0x%llX UniqueCaller=Persona5Royal.exe+0x1BB6BC ManagerSlots=Persona5Royal.exe+0x%llX+0x%llX Manager=%p Source=%p Matrix=%p WriteBeforeCoordinator=YES Scope=entire-0x17B160-call IncludesBothManagerUpdates=YES IncludesVisibilityAndListProduction=YES RestoreAtCoordinatorReturn=%s SupersededByEngine=%s MatrixA=DISABLED NativeBuilderHook=DISABLED Lower186AF0Hook=DISABLED Boundary186EEFPatch=DISABLED GimbalLockMitigation=normalized-quaternion-composition TranslationSpace=yaw-aware-scaled-openxr-tracking-space-to-native-camera-basis-before-head-rotation WorldCameraPositionAdjusted=YES CameraWorld=(%.6f %.6f %.6f) BeforeR0=(%.6f %.6f %.6f %.6f) BeforeR1=(%.6f %.6f %.6f %.6f) BeforeR2=(%.6f %.6f %.6f %.6f) BeforeR3=(%.6f %.6f %.6f %.6f) AfterR0=(%.6f %.6f %.6f %.6f) AfterR1=(%.6f %.6f %.6f %.6f) AfterR2=(%.6f %.6f %.6f %.6f) AfterR3=(%.6f %.6f %.6f %.6f)",
                        static_cast<long>(logIndex),
                        static_cast<long>(callIndex),
                        static_cast<unsigned long>(GetCurrentThreadId()),
                        SimYawPhaseName(timing.phase),
                        static_cast<long>(timing.phase),
                        mutation.managerSlot,
                        poseSample.providerName,
                        poseSample.backendName,
                        poseSample.realPoseBackend ? "YES" : "NO",
                        poseSample.sharedMemoryConnected ? "YES" : "NO",
                        poseSample.fallbackToStub ? "YES" : "NO",
                        static_cast<long>(poseSample.sampleId),
                        poseSample.valid ? "YES" : "NO",
                        pose.useOrientationQuaternion ? "YES" : "NO",
                        pose.orientationQuaternion[0],
                        pose.orientationQuaternion[1],
                        pose.orientationQuaternion[2],
                        pose.orientationQuaternion[3],
                        timing.yawDegrees,
                        pose.yawRadians * (180.0f / kPi),
                        pose.pitchRadians * (180.0f / kPi),
                        pose.rollRadians * (180.0f / kPi),
                        pose.hasRawOpenXRTrackingDeltaMeters ? "YES" : "NO",
                        pose.rawOpenXRTrackingDeltaMeters[0],
                        pose.rawOpenXRTrackingDeltaMeters[1],
                        pose.rawOpenXRTrackingDeltaMeters[2],
                        pose.localTranslation[0],
                        pose.localTranslation[1],
                        pose.localTranslation[2],
                        cameraStartLocalZOffset,
                        pose.localTranslation[0],
                        pose.localTranslation[1],
                        pose.localTranslation[2] + cameraStartLocalZOffset,
                        static_cast<unsigned long long>(kSceneListCoordinatorOffset),
                        static_cast<unsigned long long>(kSceneListTopLevelFrameStateOffset),
                        static_cast<unsigned long long>(kUpstreamCameraManagerSlotsOffset),
                        mutation.manager,
                        mutation.source,
                        mutation.matrixAddress,
                        mutation.restored ? "YES" : "NO",
                        mutation.superseded ? "YES" : "NO",
                        mutation.cameraWorldPosition[0],
                        mutation.cameraWorldPosition[1],
                        mutation.cameraWorldPosition[2],
                        mutation.native[0], mutation.native[1],
                        mutation.native[2], mutation.native[3],
                        mutation.native[4], mutation.native[5],
                        mutation.native[6], mutation.native[7],
                        mutation.native[8], mutation.native[9],
                        mutation.native[10], mutation.native[11],
                        mutation.native[12], mutation.native[13],
                        mutation.native[14], mutation.native[15],
                        mutation.yawed[0], mutation.yawed[1],
                        mutation.yawed[2], mutation.yawed[3],
                        mutation.yawed[4], mutation.yawed[5],
                        mutation.yawed[6], mutation.yawed[7],
                        mutation.yawed[8], mutation.yawed[9],
                        mutation.yawed[10], mutation.yawed[11],
                        mutation.yawed[12], mutation.yawed[13],
                        mutation.yawed[14], mutation.yawed[15]);
                }
            }

            InterlockedExchange(&gCoordinatorYawBusy, 0);
        }
    }

    bool InstallSceneListCoordinatorHook()
    {
        HMODULE exe = GetModuleHandleW(nullptr);
        const uintptr_t exeBase = reinterpret_cast<uintptr_t>(exe);
        const uintptr_t exeSize = ModuleImageSize(exe);
        constexpr uint8_t expected[10] = {
            0x48, 0x89, 0x5C, 0x24, 0x08,
            0x57, 0x48, 0x83, 0xEC, 0x60
        };

        if (!exeBase ||
            !exeSize ||
            kSceneListCoordinatorOffset + sizeof(expected) > exeSize)
        {
            KAI_Log("[TOP-LEVEL-CAMERA-COORDINATOR-HOOK] Install FAILED Reason=BadExeRange ExeBase=%p ExeSize=0x%llX",
                reinterpret_cast<void*>(exeBase),
                static_cast<unsigned long long>(exeSize));
            return false;
        }

        const uintptr_t address = exeBase + kSceneListCoordinatorOffset;
        uint8_t actual[sizeof(expected)]{};
        if (!SafeReadBytes(reinterpret_cast<void*>(address), actual, sizeof(actual)) ||
            memcmp(actual, expected, sizeof(expected)) != 0)
        {
            KAI_Log("[TOP-LEVEL-CAMERA-COORDINATOR-HOOK] Validate FAILED Target=+0x%llX Address=%p Expected=%02X %02X %02X %02X %02X %02X %02X %02X %02X %02X Actual=%02X %02X %02X %02X %02X %02X %02X %02X %02X %02X NoHook=YES",
                static_cast<unsigned long long>(kSceneListCoordinatorOffset),
                reinterpret_cast<void*>(address),
                expected[0], expected[1], expected[2], expected[3], expected[4],
                expected[5], expected[6], expected[7], expected[8], expected[9],
                actual[0], actual[1], actual[2], actual[3], actual[4],
                actual[5], actual[6], actual[7], actual[8], actual[9]);
            return false;
        }

        void* target = reinterpret_cast<void*>(address);
        MH_STATUS status =
            MH_CreateHook(
                target,
                reinterpret_cast<void*>(&HookSceneListCoordinator),
                reinterpret_cast<void**>(&gOriginalSceneListCoordinator));
        if (status == MH_ERROR_ALREADY_CREATED)
            status = MH_OK;

        const bool ok = status == MH_OK && MH_EnableHook(target) == MH_OK;
        KAI_Log("[TOP-LEVEL-CAMERA-COORDINATOR-HOOK] Install %s Target=Persona5Royal.exe+0x%llX Address=%p UniqueTopLevelCaller=+0x1BB6BC PoseProvider=%s PrimaryPoseBackend=%s SecondaryPoseBackend=%s FallbackPoseBackend=%s ProviderInterface=YES SharedMemoryBridge=AVAILABLE Mapping=%s UpstreamPose=YES SimulatedCameraMovement=DISABLED NativeCameraWhenNoValidHeadsetPose=YES OpenXRHeadTranslationWorldScale=%.3f OpenXRHeadDepthTranslationWorldScale=%.3f OpenXRDepthTranslationSign=POSITIVE_Z_DELTA CameraStartLocalZOffset=%.3f TranslationSpace=yaw-aware-scaled-openxr-tracking-space-to-native-camera-basis-before-head-rotation ManagerSlots=Persona5Royal.exe+0x%llX+0x%llX ManagerCount=%d SourcePointer=manager+0x%llX SourceMatrix=source+0x%llX Scope=entire-coordinator-call IncludesManagerUpdatesAndVisibilityListProduction=YES ExactRestoreAtReturn=YES MatrixA=DISABLED LowerYawHooks=DISABLED GimbalLockMitigation=normalized-quaternion-composition CallsOriginal=YES Status=%d",
            ok ? "OK" : "FAILED",
            static_cast<unsigned long long>(kSceneListCoordinatorOffset),
            target,
            kPoseProviderName,
            kOpenXRHeadPoseBackendName,
            kSharedPoseBackendName,
            kPoseProviderBackendName,
            kSharedPoseMappingName,
            kOpenXRHeadTranslationWorldScale,
            kOpenXRHeadDepthTranslationWorldScale,
            GetCameraStartLocalZOffset(),
            static_cast<unsigned long long>(kSceneListTopLevelFrameStateOffset),
            static_cast<unsigned long long>(kUpstreamCameraManagerSlotsOffset),
            kUpstreamCameraManagerCount,
            static_cast<unsigned long long>(kUpstreamWholeCameraManagerSourcePointerOffset),
            static_cast<unsigned long long>(kActiveCameraBuilderSourceMatrixOffset),
            static_cast<int>(status));
        return ok;
    }

    void LogShutdownSummary()
    {
        const LONG writes = InterlockedCompareExchange(&gCoordinatorYawWrites, 0, 0);
        const LONG restores = InterlockedCompareExchange(&gCoordinatorYawRestores, 0, 0);
        const LONG superseded =
            InterlockedCompareExchange(&gCoordinatorYawSuperseded, 0, 0);
        const LONG poseSamples =
            InterlockedCompareExchange(&gPoseProviderSamples, 0, 0);
        const LONG poseFailures =
            InterlockedCompareExchange(&gPoseProviderFailures, 0, 0);
        const LONG sharedPoseSamples =
            InterlockedCompareExchange(&gSharedPoseSamples, 0, 0);
        const LONG sharedPoseFallbackSamples =
            InterlockedCompareExchange(&gSharedPoseFallbackSamples, 0, 0);
        const LONG sharedPoseInvalidSamples =
            InterlockedCompareExchange(&gSharedPoseInvalidSamples, 0, 0);
        const LONG sharedPoseConnectAttempts =
            InterlockedCompareExchange(&gSharedPoseConnectAttempts, 0, 0);
        const LONG sharedPoseConnectSuccesses =
            InterlockedCompareExchange(&gSharedPoseConnectSuccesses, 0, 0);
        const LONG openXRHeadPoseSamples =
            InterlockedCompareExchange(&gOpenXRHeadPoseSamples, 0, 0);
        const LONG openXRHeadPoseInvalidSamples =
            InterlockedCompareExchange(&gOpenXRHeadPoseInvalidSamples, 0, 0);
        const LONG openXRHeadPoseRecenterRequests =
            InterlockedCompareExchange(&gOpenXRHeadPoseRecenterRequests, 0, 0);
        const LONG openXRHeadPoseRecenterSerial =
            InterlockedCompareExchange(&gOpenXRHeadPoseRecenterSerial, 0, 0);

        KAI_Log("[TOP-LEVEL-CAMERA-COORDINATOR-POSE-SUMMARY] Calls=%ld Writes=%ld Restores=%ld SupersededByEngine=%ld Failures=%ld Logs=%ld PoseProviderSamples=%ld PoseProviderFailures=%ld OpenXRHeadPoseSamples=%ld OpenXRHeadPoseInvalidSamples=%ld OpenXRHeadPoseRecenterRequests=%ld OpenXRHeadPoseRecenterSerial=%ld OpenXRHeadTranslationWorldScale=%.3f OpenXRHeadDepthTranslationWorldScale=%.3f OpenXRDepthTranslationSign=POSITIVE_Z_DELTA CameraStartLocalZOffset=%.3f SharedPoseSamples=%ld NoValidHeadsetPoseSamples=%ld SharedPoseInvalidSamples=%ld SharedPoseConnectAttempts=%ld SharedPoseConnectSuccesses=%ld ReleasedOrSuperseded=%s Enabled=YES Target=Persona5Royal.exe+0x%llX UniqueCaller=Persona5Royal.exe+0x1BB6BC PoseProvider=%s PrimaryPoseBackend=%s SecondaryPoseBackend=%s FallbackPoseBackend=%s ProviderInterface=YES SharedMemoryBridge=AVAILABLE Mapping=%s SimulatedCameraMovement=DISABLED NativeCameraWhenNoValidHeadsetPose=YES ManagerSlots=Persona5Royal.exe+0x%llX+0x%llX ManagerCount=%d SourcePointer=manager+0x%llX SourceMatrix=source+0x%llX TranslationSpace=yaw-aware-scaled-openxr-tracking-space-to-native-camera-basis-before-head-rotation Scope=entire-coordinator-call IncludesManagerUpdatesAndVisibilityListProduction=YES ExactRestoreAtReturn=YES MatrixA=DISABLED LowerYawHooks=DISABLED GimbalLockMitigation=normalized-quaternion-composition",
            static_cast<long>(InterlockedCompareExchange(&gCoordinatorCalls, 0, 0)),
            static_cast<long>(writes),
            static_cast<long>(restores),
            static_cast<long>(superseded),
            static_cast<long>(InterlockedCompareExchange(&gCoordinatorYawFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gCoordinatorYawLogs, 0, 0)),
            static_cast<long>(poseSamples),
            static_cast<long>(poseFailures),
            static_cast<long>(openXRHeadPoseSamples),
            static_cast<long>(openXRHeadPoseInvalidSamples),
            static_cast<long>(openXRHeadPoseRecenterRequests),
            static_cast<long>(openXRHeadPoseRecenterSerial),
            kOpenXRHeadTranslationWorldScale,
            kOpenXRHeadDepthTranslationWorldScale,
            GetCameraStartLocalZOffset(),
            static_cast<long>(sharedPoseSamples),
            static_cast<long>(sharedPoseFallbackSamples),
            static_cast<long>(sharedPoseInvalidSamples),
            static_cast<long>(sharedPoseConnectAttempts),
            static_cast<long>(sharedPoseConnectSuccesses),
            writes == restores + superseded ? "YES" : "NO",
            static_cast<unsigned long long>(kSceneListCoordinatorOffset),
            kPoseProviderName,
            kOpenXRHeadPoseBackendName,
            kSharedPoseBackendName,
            kPoseProviderBackendName,
            kSharedPoseMappingName,
            static_cast<unsigned long long>(kSceneListTopLevelFrameStateOffset),
            static_cast<unsigned long long>(kUpstreamCameraManagerSlotsOffset),
            kUpstreamCameraManagerCount,
            static_cast<unsigned long long>(kUpstreamWholeCameraManagerSourcePointerOffset),
            static_cast<unsigned long long>(kActiveCameraBuilderSourceMatrixOffset));
        KAI_Log("[OPENXR-GAME-FRAME-COPY-SUMMARY] Attempts=%ld Successes=%ld Failures=%ld BlitAttempts=%ld BlitSuccesses=%ld BlitFailures=%ld BlitFallbacks=%ld PreferredCopyMode=%s FallbackCopyMode=CENTER_UNSCALED_COPY_SUBRESOURCE_REGION Scaling=%s HeadsetViewZoom=%.3f ProjectionHorizontalFovScale=%.3f ProjectionTopFovScale=%.3f ProjectionBottomFovScale=%.3f LeftRightUniformSqueeze=YES TopBottomIndependent=YES MonoOnly=YES SDRGammaPolicy=%s ProjectionPosePolicy=MONO_CENTER_POSE_IDENTICAL_BOTH_RUNTIME_EYES RedBlueLetterbox=NO AspectFillCrop=%s HDRGuard=YES MSAAGuard=YES FramePolicy=%s FrameTarget=%ld ProjectionSubmissionPaused=%s F10SoftStopRequests=%ld ExitSessionRequests=%ld ExitSessionFailures=%ld HeadsetAgnostic=YES",
            static_cast<long>(
                InterlockedCompareExchange(
                    &gOpenXRGameFrameCopyAttempts,
                    0,
                    0)),
            static_cast<long>(
                InterlockedCompareExchange(
                    &gOpenXRGameFrameCopySuccesses,
                    0,
                    0)),
            static_cast<long>(
                InterlockedCompareExchange(
                    &gOpenXRGameFrameCopyFailures,
                    0,
                    0)),
            static_cast<long>(
                InterlockedCompareExchange(
                    &gOpenXRGameFrameBlitAttempts,
                    0,
                    0)),
            static_cast<long>(
                InterlockedCompareExchange(
                    &gOpenXRGameFrameBlitSuccesses,
                    0,
                    0)),
            static_cast<long>(
                InterlockedCompareExchange(
                    &gOpenXRGameFrameBlitFailures,
                    0,
                    0)),
            static_cast<long>(
                InterlockedCompareExchange(
                    &gOpenXRGameFrameBlitFallbacks,
                    0,
                    0)),
            kOpenXRUseAspectFillForGameFrameBlit ?
                "ASPECT_FILL_CROP_SHADER_BLIT" :
                "FULL_SOURCE_NO_UV_CROP_SHADER_BLIT",
            kOpenXRUseAspectFillForGameFrameBlit ?
                "ASPECT_FILL_CROP_WHEN_SHADER_BLIT_SUCCEEDS" :
                "FULL_SOURCE_NO_UV_CROP_WHEN_SHADER_BLIT_SUCCEEDS",
            kOpenXRHeadsetViewFillZoom,
            GetProjectionFovScale(),
            GetProjectionTopFovScale(),
            GetProjectionBottomFovScale(),
            kOpenXRUseSDRUnormRTVForGameFrameBlit ?
                "SDR_UNORM_RTV_TO_AVOID_DOUBLE_SRGB_GAMMA" :
                "RUNTIME_SELECTED_RTV_FORMAT",
            kOpenXRUseAspectFillForGameFrameBlit ? "YES" : "NO",
            kOpenXRSubmitProjectionFramesUntilShutdown ?
                "UNTIL_SHUTDOWN" :
                "BOUNDED_DIAGNOSTIC",
            static_cast<long>(kOpenXRHeldDiagnosticProjectionFrameTarget),
            InterlockedCompareExchange(
                &gOpenXRProjectionSubmissionPaused,
                0,
                0) != 0 ? "YES" : "NO",
            static_cast<long>(
                InterlockedCompareExchange(
                    &gF10SoftStopRequests,
                    0,
                    0)),
            static_cast<long>(
                InterlockedCompareExchange(
                    &gOpenXRExitSessionRequests,
                    0,
                    0)),
            static_cast<long>(
                InterlockedCompareExchange(
                    &gOpenXRExitSessionFailures,
                    0,
                    0)));
        KAI_Log("[OPENXR-EVENT-SUMMARY] InitializeAttempts=%ld InitializeFailures=%ld SystemUnavailableFailures=%ld HeldInstance=%s SystemReady=%s D3D11ExtensionAvailable=%s D3D11ExtensionEnabled=%s SystemRetryIntervalMs=%lu SessionRetryIntervalMs=%lu Polls=%ld EventLogs=%ld EventFailures=%ld SessionCreateAttempts=%ld DiagnosticProbeCompleted=%s DiagnosticTeardowns=%ld KeepDiagnosticSessionAlive=%s SingleFrameProbeAttempts=%ld SingleFrameProbeSuccesses=%ld SingleFrameProbeFailures=%ld SwapchainFormatEnumerations=%ld SwapchainFormatFailures=%ld SwapchainCreateAttempts=%ld SwapchainCreateFailures=%ld SwapchainImageEnumerations=%ld SwapchainImageFailures=%ld SwapchainLifecycleAttempts=%ld SwapchainLifecycleSuccesses=%ld SwapchainLifecycleFailures=%ld SwapchainLifecycleTimeouts=%ld SwapchainImageWriteAttempts=%ld SwapchainImageWriteSuccesses=%ld SwapchainImageWriteFailures=%ld SwapchainImageReadbackAttempts=%ld SwapchainImageReadbackSuccesses=%ld SwapchainImageReadbackFailures=%ld SwapchainsEverReady=%s BridgeCreateAttempts=%ld BridgeCreateFailures=%ld BridgeClearCalls=%ld BridgeClearFailures=%ld BridgeReadbackAttempts=%ld BridgeReadbackSuccesses=%ld BridgeReadbackFailures=%ld BridgeResourcesReady=%s BridgeResourcesEverReady=%s SelectedSwapchainFormatValid=%s SelectedSwapchainFormat=%lld(%s) SelectionPolicy=%s GameSwapChainDescValid=%s GameBackBufferFormat=%d(%s) GameHDRLikely=%s GameMSAA=%s GameSamples=%u GameQuality=%u ViewConfigValid=%s EyeRecommended=%ux%u RecommendedSamples=%u MaxSamples=%u PlannedSwapchainSamples=%u FutureResolveForGameMSAA=%s BeginSessionAttempts=%ld BeginSessionDeferrals=%ld BeginSessionFailures=%ld EndSessionAttempts=%ld EndSessionFailures=%ld SessionStateChanges=%ld LastSessionState=%d(%s) SessionBegun=%s BeginSessionPolicy=TRANSIENT_SINGLE_PROJECTION_LAYER_DIAGNOSTIC_END_SESSION_ONLY_ON_STOPPING FrameWaits=%ld FrameBegins=%ld FrameEnds=%ld FrameFailures=%ld ViewLocateAttempts=%ld ViewLocateSuccesses=%ld ViewLocateFailures=%ld ProjectionLayerAttempts=%ld ProjectionLayerSuccesses=%ld ProjectionLayerFailures=%ld LastPredictedDisplayTime=%lld LastPredictedDisplayPeriod=%lld LastShouldRender=%s BlendModeValid=%s BlendMode=%d(%s) SwapchainCreate=TRANSIENT_SINGLE_PROJECTION_LAYER_DIAGNOSTIC_AFTER_TYPELESS_TYPED_RTV_SWAPCHAIN_WRITE_READBACK BridgeTextures=GAME_D3D11_OWNED_OFFSCREEN_CLEAR_AND_PIXEL_READBACK Layers=1_IF_PROJECTION_READY PoseLocate=YES ProjectionLayer=YES_OR_FAILED_SEE_COUNTERS CameraPoseSource=OPENXR_LOCATED_VIEW_CENTER_POSE_THEN_SHARED_MEMORY_THEN_STUB HeadsetTakeoverExpected=YES DiagnosticColors=LEFT_RED_RIGHT_BLUE HeadsetAgnostic=YES",
            static_cast<long>(InterlockedCompareExchange(&gOpenXRInitializeAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRInitializeFailures, 0, 0)),
            static_cast<long>(
                InterlockedCompareExchange(
                    &gOpenXRSystemUnavailableFailures,
                    0,
                    0)),
            gOpenXRInstance != XR_NULL_HANDLE ? "YES" : "NO",
            gOpenXRSystemId != XR_NULL_SYSTEM_ID ? "YES" : "NO",
            gOpenXRD3D11ExtensionAvailable ? "YES" : "NO",
            gOpenXRD3D11ExtensionEnabled ? "YES" : "NO",
            static_cast<unsigned long>(kOpenXRSystemRetryIntervalMs),
            static_cast<unsigned long>(kOpenXRSessionRetryIntervalMs),
            static_cast<long>(InterlockedCompareExchange(&gOpenXREventPolls, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXREventLogs, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXREventFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSessionCreateAttempts, 0, 0)),
            InterlockedCompareExchange(
                &gOpenXRDiagnosticSessionProbeCompleted,
                0,
                0) != 0 ? "YES" : "NO",
            static_cast<long>(
                InterlockedCompareExchange(
                    &gOpenXRDiagnosticSessionTeardowns,
                    0,
                    0)),
            kOpenXRKeepDiagnosticSessionAlive ? "YES" : "NO",
            static_cast<long>(InterlockedCompareExchange(&gOpenXRTransientBeginEndHandshakeAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRTransientBeginEndHandshakeSuccesses, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRTransientBeginEndHandshakeFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainFormatEnumerations, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainFormatFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainCreateAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainCreateFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainImageEnumerations, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainImageFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainAcquireReleaseProbeAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainAcquireReleaseProbeSuccesses, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainAcquireReleaseProbeFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainAcquireReleaseProbeTimeouts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainImageWriteProbeAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainImageWriteProbeSuccesses, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainImageWriteProbeFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainImageReadbackProbeAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainImageReadbackProbeSuccesses, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSwapchainImageReadbackProbeFailures, 0, 0)),
            gOpenXRColorSwapchainsEverReady ? "YES" : "NO",
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBridgeCreateAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBridgeCreateFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBridgeClearCalls, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBridgeClearFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBridgeReadbackAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBridgeReadbackSuccesses, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBridgeReadbackFailures, 0, 0)),
            gOpenXRBridgeResourcesReady ? "YES" : "NO",
            gOpenXRBridgeResourcesEverReady ? "YES" : "NO",
            gOpenXRSelectedColorSwapchainFormatValid ? "YES" : "NO",
            static_cast<long long>(gOpenXRSelectedColorSwapchainFormat),
            DxgiFormatName(gOpenXRSelectedColorSwapchainFormat),
            gGameSwapChainHDRLikely ? "HDR_GAME_PREFERS_FLOAT_OR_10BIT" : "SDR_GAME_PREFERS_SRGB",
            gGameSwapChainDescValid ? "YES" : "NO",
            static_cast<int>(gGameSwapChainFormat),
            DxgiFormatName(gGameSwapChainFormat),
            gGameSwapChainHDRLikely ? "YES" : "NO",
            gGameSwapChainDescValid && gGameSwapChainSampleDesc.Count > 1 ? "YES" : "NO",
            gGameSwapChainDescValid ? gGameSwapChainSampleDesc.Count : 0,
            gGameSwapChainDescValid ? gGameSwapChainSampleDesc.Quality : 0,
            gOpenXRPrimaryStereoViewConfigValid ? "YES" : "NO",
            static_cast<unsigned int>(gOpenXREyeRecommendedWidth),
            static_cast<unsigned int>(gOpenXREyeRecommendedHeight),
            static_cast<unsigned int>(gOpenXREyeRecommendedSamples),
            static_cast<unsigned int>(gOpenXREyeMaxSamples),
            static_cast<unsigned int>(gOpenXRPlannedSwapchainSamples),
            gGameSwapChainDescValid &&
                gGameSwapChainSampleDesc.Count > 1 &&
                gOpenXRPlannedSwapchainSamples < gGameSwapChainSampleDesc.Count ? "YES" : "NO",
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBeginSessionAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBeginSessionDeferrals, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRBeginSessionFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXREndSessionAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXREndSessionFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRSessionStateChanges, 0, 0)),
            static_cast<int>(gOpenXRSessionState),
            SessionStateName(gOpenXRSessionState),
            IsOpenXRSessionBegun() ? "YES" : "NO",
            static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameWaits, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameBegins, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameEnds, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRFrameFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRViewLocateAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRViewLocateSuccesses, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRViewLocateFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRProjectionLayerAttempts, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRProjectionLayerSuccesses, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gOpenXRProjectionLayerFailures, 0, 0)),
            static_cast<long long>(gOpenXRLastPredictedDisplayTime),
            static_cast<long long>(gOpenXRLastPredictedDisplayPeriod),
            gOpenXRLastShouldRender ? "YES" : "NO",
            gOpenXREnvironmentBlendModeValid ? "YES" : "NO",
            static_cast<int>(gOpenXREnvironmentBlendMode),
            EnvironmentBlendModeName(gOpenXREnvironmentBlendMode));
    }

    DWORD WINAPI ControlThreadProc(void*)
    {
        KAI_Log("[BUILD] %s", kBuildId);
        KAI_Log("[INFO] Coordinator-source mono-only 6DOF headset pose provider build. Runtime mutation consumes a provider sample interface through the +0x17B160 camera/visibility coordinator source matrix. OpenXR is linked in-process for the injected DLL and performs loader, held-instance retryable system discovery, D3D11 requirements, runtime view configuration, environment blend mode discovery, game D3D11 adapter-match diagnostics, game swapchain AA/HDR diagnostics, OpenXR session/reference-space creation from the matched game D3D11 device, swapchain format discovery/selection, color swapchain creation and D3D11 image enumeration. Projection layer submission is deferred until the next real game Present so the first compositor frame has a game swapchain source. The held session then submits projection layers continuously until shutdown from the game Present hook and tries a guarded full-eye D3D11 shader blit with full-source no-UV-crop sampling and 1.00x headset-view zoom from the live game backbuffer into both OpenXR runtime eye images using identical centered mono pose and FOV. SDR game-frame blits use a UNORM render-target view over the typeless runtime texture to avoid double sRGB gamma encoding. F4/F5 squeeze or move apart the left and right OpenXR projection FOV edges uniformly without changing top/bottom FOV; PageUp/PageDown tune the top and bottom headset-view FOV uniformly without changing left/right FOV; F6/F7 tune the camera starting local Z offset. OpenXR located-view center pose now feeds the upstream camera provider immediately when a valid sample exists, auto-recenters on the first valid sample, can be recentered again with F8, and uses positive OpenXR Z delta with a separate 350.0 depth scale for depth translation. Horizontal position deltas remain in recentered OpenXR tracking space but are decomposed against the current headset yaw before scaling, so physical depth motion gets the 350.0 depth scale at 0, 90, and 180 degrees while physical strafe keeps the 100.0 lateral scale. If no valid headset pose is available, the coordinator hook does not write camera matrices and the native game camera continues unchanged. The old center-unscaled CopySubresourceRegion path remains as a fallback if shader setup fails. The copy path is intentionally guarded for HDR, MSAA, cross-device, and incompatible-format cases so future AA/HDR work reports SKIPPED reasons instead of silently failing. The OpenXR path uses runtime-discovered capabilities instead of headset-specific constants. The named shared-memory bridge remains as an optional packet contract/diagnostic fallback. No simulated camera movement, stereo diagnostics, or separate pose feeder executable are part of the solution. Pose composition uses normalized quaternions before producing the row-vector source matrix; yaw-aware scaled OpenXR tracking-space translation is applied through the native camera basis before headset rotation. Matrix A, CPU D0, D3D buffer/upload mutation hooks, Capstone surveys, traversal hooks, branch patches, page guards, hardware breakpoints, F3 capture, and other legacy probes remain removed from the active code path.");
        LogOpenXRLoaderProbe();
        RetryInitializeOpenXRInstanceSystemProbeIfNeeded(true);
        KAI_Log("[INFO] PoseProvider=%s PrimaryPoseBackend=%s SecondaryPoseBackend=%s FallbackPoseBackend=%s ProviderInterface=YES SharedMemoryBridge=AVAILABLE Mapping=%s PacketMagic=0x%08X PacketVersion=%u PacketBytes=%u WarmupMs=%lu OpenXRHeadTranslationWorldScale=%.3f OpenXRHeadDepthTranslationWorldScale=%.3f OpenXRDepthTranslationSign=POSITIVE_Z_DELTA CameraStartLocalZOffset=%.3f CameraStartLocalZOffsetStep=%.3f SimulatedCameraMovement=DISABLED NativeCameraWhenNoValidHeadsetPose=YES HeadsetCopyScaling=FULL_SOURCE_NO_UV_CROP HeadsetViewZoom=%.3f ProjectionHorizontalFovScale=%.3f ProjectionHorizontalFovScaleStep=%.3f ProjectionTopFovScale=%.3f ProjectionBottomFovScale=%.3f ProjectionVerticalFovScaleStep=%.3f UniformLeftRightFovControls=YES UniformTopBottomFovControls=YES MonoOnly=YES ManagerSlots=Persona5Royal.exe+0x%llX+0x%llX SourcePointer=manager+0x%llX SourceMatrix=source+0x%llX F4=squeeze-left-right-openxr-projection-fov F5=move-apart-left-right-openxr-projection-fov PageDown=shorter-top-bottom-openxr-projection-fov PageUp=taller-top-bottom-openxr-projection-fov F6=camera-start-z-closer F7=camera-start-z-farther F8=recenter-openxr-head-pose F10=soft-stop-openxr-no-dll-unload.",
            kPoseProviderName,
            kOpenXRHeadPoseBackendName,
            kSharedPoseBackendName,
            kPoseProviderBackendName,
            kSharedPoseMappingName,
            static_cast<unsigned int>(kSharedPoseMagic),
            static_cast<unsigned int>(kSharedPoseVersion),
            static_cast<unsigned int>(sizeof(SharedPosePacketV1)),
            static_cast<unsigned long>(kSimWarmupMs),
            kOpenXRHeadTranslationWorldScale,
            kOpenXRHeadDepthTranslationWorldScale,
            GetCameraStartLocalZOffset(),
            static_cast<float>(kOpenXRCameraStartLocalZOffsetStepMicroUnits) /
                kOpenXRCameraStartLocalZOffsetMicroScale,
            kOpenXRHeadsetViewFillZoom,
            GetProjectionFovScale(),
            static_cast<float>(kOpenXRProjectionFovScaleStepMicro) /
                kOpenXRProjectionFovScaleMicroScale,
            GetProjectionTopFovScale(),
            GetProjectionBottomFovScale(),
            static_cast<float>(kOpenXRProjectionVerticalFovScaleStepMicro) /
                kOpenXRProjectionFovScaleMicroScale,
            static_cast<unsigned long long>(kSceneListTopLevelFrameStateOffset),
            static_cast<unsigned long long>(kUpstreamCameraManagerSlotsOffset),
            static_cast<unsigned long long>(kUpstreamWholeCameraManagerSourcePointerOffset),
            static_cast<unsigned long long>(kActiveCameraBuilderSourceMatrixOffset));

        bool minHookInitialized = false;
        if (MH_Initialize() != MH_OK)
        {
            KAI_Log("[ERROR] MH_Initialize failed");
            InterlockedExchange(&gRunning, 0);
        }
        else
        {
            minHookInitialized = true;
        }

        if (minHookInitialized && !InstallSceneListCoordinatorHook())
        {
            KAI_Log("[ERROR] Coordinator hook unavailable; no camera mutation will run.");
        }

        if (minHookInitialized && !InstallGameD3D11SwapChainProbeHook())
        {
            KAI_Log("[WARN] D3D11 swap-chain probe unavailable; OpenXR session creation will remain gated off.");
        }

        while (InterlockedCompareExchange(&gRunning, 1, 1) == 1)
        {
            RetryInitializeOpenXRInstanceSystemProbeIfNeeded(false);
            PollOpenXREvents();

            if ((GetAsyncKeyState(VK_F4) & 1) != 0)
            {
                const float newScale =
                    AdjustProjectionFovScale(false);
                KAI_Log("[F4] OpenXR left/right projection FOV squeezed inward uniformly. ProjectionHorizontalFovScale=%.3f Step=%.3f Min=%.3f Max=%.3f AffectsLeftFov=YES AffectsRightFov=YES AffectsTopBottomFov=NO MonoOnly=YES DllUnload=NO GamePresentContinues=YES",
                    newScale,
                    static_cast<float>(kOpenXRProjectionFovScaleStepMicro) /
                        kOpenXRProjectionFovScaleMicroScale,
                    static_cast<float>(kOpenXRProjectionFovScaleMinMicro) /
                        kOpenXRProjectionFovScaleMicroScale,
                    static_cast<float>(kOpenXRProjectionFovScaleMaxMicro) /
                        kOpenXRProjectionFovScaleMicroScale);
            }

            if ((GetAsyncKeyState(VK_F5) & 1) != 0)
            {
                const float newScale =
                    AdjustProjectionFovScale(true);
                KAI_Log("[F5] OpenXR left/right projection FOV moved outward uniformly. ProjectionHorizontalFovScale=%.3f Step=%.3f Min=%.3f Max=%.3f AffectsLeftFov=YES AffectsRightFov=YES AffectsTopBottomFov=NO MonoOnly=YES DllUnload=NO GamePresentContinues=YES",
                    newScale,
                    static_cast<float>(kOpenXRProjectionFovScaleStepMicro) /
                        kOpenXRProjectionFovScaleMicroScale,
                    static_cast<float>(kOpenXRProjectionFovScaleMinMicro) /
                        kOpenXRProjectionFovScaleMicroScale,
                    static_cast<float>(kOpenXRProjectionFovScaleMaxMicro) /
                        kOpenXRProjectionFovScaleMicroScale);
            }

            if ((GetAsyncKeyState(VK_NEXT) & 1) != 0)
            {
                const float newScale =
                    AdjustProjectionVerticalFovScale(false);
                KAI_Log("[PAGEDOWN] OpenXR top/bottom projection FOV shortened uniformly. ProjectionVerticalFovScale=%.3f ProjectionTopFovScale=%.3f ProjectionBottomFovScale=%.3f EffectiveVerticalFovScale=%.3f Step=%.3f Min=%.3f Max=%.3f AffectsTopFov=YES AffectsBottomFov=YES AffectsHorizontalFov=NO MonoOnly=YES DllUnload=NO GamePresentContinues=YES",
                    newScale,
                    GetProjectionTopFovScale(),
                    GetProjectionBottomFovScale(),
                    newScale,
                    static_cast<float>(
                        kOpenXRProjectionVerticalFovScaleStepMicro) /
                        kOpenXRProjectionFovScaleMicroScale,
                    static_cast<float>(
                        kOpenXRProjectionVerticalFovScaleMinMicro) /
                        kOpenXRProjectionFovScaleMicroScale,
                    static_cast<float>(
                        kOpenXRProjectionVerticalFovScaleMaxMicro) /
                        kOpenXRProjectionFovScaleMicroScale);
            }

            if ((GetAsyncKeyState(VK_PRIOR) & 1) != 0)
            {
                const float newScale =
                    AdjustProjectionVerticalFovScale(true);
                KAI_Log("[PAGEUP] OpenXR top/bottom projection FOV increased uniformly. ProjectionVerticalFovScale=%.3f ProjectionTopFovScale=%.3f ProjectionBottomFovScale=%.3f EffectiveVerticalFovScale=%.3f Step=%.3f Min=%.3f Max=%.3f AffectsTopFov=YES AffectsBottomFov=YES AffectsHorizontalFov=NO MonoOnly=YES DllUnload=NO GamePresentContinues=YES",
                    newScale,
                    GetProjectionTopFovScale(),
                    GetProjectionBottomFovScale(),
                    newScale,
                    static_cast<float>(
                        kOpenXRProjectionVerticalFovScaleStepMicro) /
                        kOpenXRProjectionFovScaleMicroScale,
                    static_cast<float>(
                        kOpenXRProjectionVerticalFovScaleMinMicro) /
                        kOpenXRProjectionFovScaleMicroScale,
                    static_cast<float>(
                        kOpenXRProjectionVerticalFovScaleMaxMicro) /
                        kOpenXRProjectionFovScaleMicroScale);
            }

            if ((GetAsyncKeyState(VK_F6) & 1) != 0)
            {
                const float newOffset =
                    AdjustCameraStartLocalZOffset(false);
                KAI_Log("[F6] Camera starting local Z offset moved closer. CameraStartLocalZOffset=%.3f Step=%.3f MonoOnly=YES DllUnload=NO GamePresentContinues=YES",
                    newOffset,
                    static_cast<float>(
                        kOpenXRCameraStartLocalZOffsetStepMicroUnits) /
                        kOpenXRCameraStartLocalZOffsetMicroScale);
            }

            if ((GetAsyncKeyState(VK_F7) & 1) != 0)
            {
                const float newOffset =
                    AdjustCameraStartLocalZOffset(true);
                KAI_Log("[F7] Camera starting local Z offset moved farther back. CameraStartLocalZOffset=%.3f Step=%.3f MonoOnly=YES DllUnload=NO GamePresentContinues=YES",
                    newOffset,
                    static_cast<float>(
                        kOpenXRCameraStartLocalZOffsetStepMicroUnits) /
                        kOpenXRCameraStartLocalZOffsetMicroScale);
            }

            if ((GetAsyncKeyState(VK_F8) & 1) != 0)
            {
                const LONG requestSerial =
                    InterlockedIncrement(&gOpenXRHeadPoseRecenterRequests);
                KAI_Log("[F8] OpenXR head-pose recenter requested. Serial=%ld Action=RECENTER_NEXT_VALID_XR_LOCATE_VIEWS_SAMPLE DllUnload=NO GamePresentContinues=YES",
                    static_cast<long>(requestSerial));
            }

            if ((GetAsyncKeyState(VK_F10) & 1) != 0)
            {
                const LONG requestIndex =
                    InterlockedIncrement(&gF10SoftStopRequests);
                if (kF10SoftStopWithoutDllUnload)
                {
                    InterlockedExchange(
                        &gOpenXRProjectionSubmissionPaused,
                        1);
                    KAI_Log("[F10] SoftStop requested. RequestIndex=%ld Action=PAUSE_OPENXR_PROJECTION_SUBMISSION_AND_REQUEST_SESSION_EXIT DllUnload=NO HookRemoval=NO DestroyOpenXRResources=NO GamePresentContinues=YES",
                        static_cast<long>(requestIndex));
                    RequestOpenXRSessionExitIfBegun("F10_SOFT_STOP");
                    LogShutdownSummary();
                    continue;
                }

                KAI_Log("[F10] Shutdown requested.");
                InterlockedExchange(&gRunning, 0);
                break;
            }

            Sleep(50);
        }

        if (minHookInitialized)
        {
            MH_DisableHook(MH_ALL_HOOKS);
            MH_Uninitialize();
        }
        CloseSharedPoseBridge();
        ShutdownOpenXRInstanceSystemProbe();
        LogShutdownSummary();
        KAI_Log("[SHUTDOWN] %s stopped.", kBuildId);
        FreeLibraryAndExitThread(gDllModule, 0);
        return 0;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        gDllModule = module;
        DisableThreadLibraryCalls(module);
        HANDLE thread = CreateThread(nullptr, 0, ControlThreadProc, nullptr, 0, nullptr);
        if (thread)
            CloseHandle(thread);
    }
    else if (reason == DLL_PROCESS_DETACH)
    {
        InterlockedExchange(&gRunning, 0);
    }

    return TRUE;
}
