// OpenVR backend.
//
// openvr_api.dll is loaded at runtime rather than linked, so a missing or broken
// SteamVR install leaves the game perfectly playable in flatscreen instead of
// failing to start. openvr.h is included only for the interface definitions and
// constants -- none of its inline helpers (VR_Init, VRSystem(), ...) are used,
// because those rely on module-local context that only exists when you link
// against the import library.

#include <windows.h>
#include <math.h>
#include <stdio.h>

#include "vr_backend.h"
#include "../../common/log.h"
#include "../../common/crash_handler.h"

// openvr.h declares the C entry points as dllimport. We never reference them
// directly -- only through GetProcAddress -- so nothing needs to be linked.
#include <openvr.h>

namespace sinvr {
namespace {

constexpr float kRadToDeg = 57.2957795131f;

//-----------------------------------------------------------------------------
// OpenVR pose -> Source pose.
//
// OpenVR: right-handed, metres, +Y up, -Z forward.
// Source: +X forward, +Y left, +Z up, ~inches.
//
// Column 2 of the tracking matrix is the device's +Z, which points *backward*
// out of the HMD. So the Source-space forward vector is:
//
//     fwd.x = -openvr.z = m[2][2]
//     fwd.y = -openvr.x = m[0][2]
//     fwd.z = -m[1][2]      (Source up is OpenVR +Y, and we negate for backward)
//
// Source yaw is atan2(fwd.y, fwd.x) and pitch is -asin(fwd.z), which reduces to
// the two expressions below. This matches the conversion used by L4D2VR and
// Portal 2 VR on the same engine family.
//-----------------------------------------------------------------------------
void MatrixToSourcePose( const vr::HmdMatrix34_t& m, float scale,
						 QAngle& angles, Vector& position )
{
	angles.x = asinf( m.m[1][2] ) * kRadToDeg;                  // pitch
	angles.y = atan2f( m.m[0][2], m.m[2][2] ) * kRadToDeg;      // yaw
	angles.z = atan2f( -m.m[1][0], m.m[1][1] ) * kRadToDeg;     // roll

	position.x = -m.m[2][3] * scale;
	position.y = -m.m[0][3] * scale;
	position.z = m.m[1][3] * scale;
}

// Same axis mapping for a free vector.
//
// vVelocity is expressed in the tracking space the transform's translation
// lives in, so it converts with exactly the columns used above -- x from -z,
// y from -x, z from +y -- and the metres-to-units scale becomes metres/s to
// units/s. Kept as its own function rather than inlined so the two can never
// disagree about which axis is which.
void HmdVectorToSource( const vr::HmdVector3_t& v, float scale, Vector& out )
{
	out.x = -v.v[2] * scale;
	out.y = -v.v[0] * scale;
	out.z = v.v[1] * scale;
}

//-----------------------------------------------------------------------------
// A bare EVRInitError number in a log from another machine is close to useless.
//-----------------------------------------------------------------------------
const char* InitErrorName( vr::EVRInitError e )
{
	switch ( e )
	{
		case vr::VRInitError_None:                        return "None";
		case vr::VRInitError_Init_InstallationNotFound:   return "Init_InstallationNotFound";
		case vr::VRInitError_Init_InstallationCorrupt:    return "Init_InstallationCorrupt";
		case vr::VRInitError_Init_VRClientDLLNotFound:    return "Init_VRClientDLLNotFound";
		case vr::VRInitError_Init_FileNotFound:           return "Init_FileNotFound";
		case vr::VRInitError_Init_FactoryNotFound:        return "Init_FactoryNotFound";
		case vr::VRInitError_Init_InterfaceNotFound:      return "Init_InterfaceNotFound";
		case vr::VRInitError_Init_InvalidInterface:       return "Init_InvalidInterface";
		case vr::VRInitError_Init_HmdNotFound:            return "Init_HmdNotFound (no headset connected)";
		case vr::VRInitError_Init_NotInitialized:         return "Init_NotInitialized";
		case vr::VRInitError_Init_PathRegistryNotFound:   return "Init_PathRegistryNotFound";
		case vr::VRInitError_Init_NoConfigPath:           return "Init_NoConfigPath";
		case vr::VRInitError_Init_NoLogPath:              return "Init_NoLogPath";
		case vr::VRInitError_Init_VRMonitorNotFound:      return "Init_VRMonitorNotFound";
		case vr::VRInitError_Init_HmdNotFoundPresenceFailed: return "Init_HmdNotFoundPresenceFailed";
		case vr::VRInitError_Init_AlreadyRunning:         return "Init_AlreadyRunning";
		case vr::VRInitError_Init_NoServerForBackgroundApp: return "Init_NoServerForBackgroundApp";
		case vr::VRInitError_Init_NotSupportedWithCompositor: return "Init_NotSupportedWithCompositor";
		case vr::VRInitError_Init_VRDashboardNotFound:    return "Init_VRDashboardNotFound";
		default:                                          return "<unmapped>";
	}
}

// Defined below, used by methods declared before it.
const char* CompositorErrorName( vr::EVRCompositorError e );

//-----------------------------------------------------------------------------
// ---- CALLS INTO THE RUNTIME, NAMED AND GUARDED -----------------------------
//
// The crash reported 2026-09-11 (Quest 2 over SteamVR's Oculus driver, RTX 3070
// laptop): ACCESS_VIOLATION reading 0x1E0 inside nvoglv32.dll, reached through
// four frames of vrclient.dll from our submit path. The fault is inside SteamVR
// and the NVIDIA driver, and the queue it was working on was already correctly
// locked -- see SubmitStereo. So every call into the runtime on the submit path
// goes through one of these, which do two things:
//
//   NAME it in ExternalCall(), so a crash report says which call rather than
//   an offset into one particular build of sinvr.dll.
//
//   GUARD it, with vr_submit_guard = 1: a fault is caught instead of ending the
//   process. The vectored handler has written the full report, stack and
//   minidump by then; the backend pauses submission and tries again later.
//
// ---- WHAT THE GUARD CANNOT DO (2026-09-21) --------------------------------
//
// The same crash, from a second player (Quest 3, NVIDIA 616.56), was caught --
// and 40 ms later the game froze for good inside DXVK. A fault caught inside the
// driver leaves whatever the driver held still held. dllmain's freeze watch now
// closes the game when that happens, rather than leaving it hung.
//
// That player's minidump also found the cause. The faulting call was
// vrclient.dll's vkCmdCopyImage, and its SOURCE -- our eye image -- was a
// freed driver object, while SteamVR's destination was intact. DXVK had moved
// the eye image in memory (defragmentation) and destroyed the old VkImage,
// which SteamVR was still copying from. Fixed in d3d9_vr.cpp by pinning the
// image before its handle is handed out.
//
// Plain functions, because __try cannot share a function with objects that
// need unwinding.
//-----------------------------------------------------------------------------
struct VRFault
{
	DWORD code;
	void* address;
	ULONG_PTR op;       // 0 read, 1 write, 8 execute
	ULONG_PTR target;   // the address it tried to touch
};
VRFault g_vrFault = {};

int CaptureVRFault( EXCEPTION_POINTERS* ep )
{
	const EXCEPTION_RECORD* rec = ep->ExceptionRecord;
	if ( !IsFatalException( rec->ExceptionCode ) )
		return EXCEPTION_CONTINUE_SEARCH;
	g_vrFault.code = rec->ExceptionCode;
	g_vrFault.address = rec->ExceptionAddress;
	g_vrFault.op = ( rec->NumberParameters >= 1 ) ? rec->ExceptionInformation[0] : 0;
	g_vrFault.target = ( rec->NumberParameters >= 2 ) ? rec->ExceptionInformation[1] : 0;
	return EXCEPTION_EXECUTE_HANDLER;
}

void EnterRuntimeCall( const char* what, bool guarded )
{
	ExternalCall() = what;
	if ( guarded )
		InterlockedIncrement( &GuardedDepth() );
}

void LeaveRuntimeCall( bool guarded )
{
	if ( guarded )
		InterlockedDecrement( &GuardedDepth() );
	ExternalCall() = nullptr;
}

vr::EVRCompositorError CallSubmit( vr::IVRCompositor* c, const char* what, bool guard,
								   vr::EVREye eye, const vr::Texture_t* tex,
								   const vr::VRTextureBounds_t* bounds, bool& faulted )
{
	faulted = false;
	vr::EVRCompositorError err = vr::VRCompositorError_None;
	EnterRuntimeCall( what, guard );
	if ( !guard )
	{
		err = c->Submit( eye, tex, bounds, vr::Submit_Default );
	}
	else
	{
		__try
		{
			err = c->Submit( eye, tex, bounds, vr::Submit_Default );
		}
		__except ( CaptureVRFault( GetExceptionInformation() ) )
		{
			faulted = true;
			err = vr::VRCompositorError_RequestFailed;
		}
	}
	LeaveRuntimeCall( guard );
	return err;
}

vr::EVRCompositorError CallWaitGetPoses( vr::IVRCompositor* c, bool guard,
										 vr::TrackedDevicePose_t* render,
										 vr::TrackedDevicePose_t* game, bool& faulted )
{
	faulted = false;
	vr::EVRCompositorError err = vr::VRCompositorError_None;
	EnterRuntimeCall( "IVRCompositor::WaitGetPoses", guard );
	if ( !guard )
	{
		err = c->WaitGetPoses( render, vr::k_unMaxTrackedDeviceCount,
							   game, vr::k_unMaxTrackedDeviceCount );
	}
	else
	{
		__try
		{
			err = c->WaitGetPoses( render, vr::k_unMaxTrackedDeviceCount,
								   game, vr::k_unMaxTrackedDeviceCount );
		}
		__except ( CaptureVRFault( GetExceptionInformation() ) )
		{
			faulted = true;
			err = vr::VRCompositorError_RequestFailed;
		}
	}
	LeaveRuntimeCall( guard );
	return err;
}

vr::EVRCompositorError CallSubmitExplicitTimingData( vr::IVRCompositor* c, bool guard,
													 bool& faulted )
{
	faulted = false;
	vr::EVRCompositorError err = vr::VRCompositorError_None;
	EnterRuntimeCall( "IVRCompositor::SubmitExplicitTimingData", guard );
	if ( !guard )
	{
		err = c->SubmitExplicitTimingData();
	}
	else
	{
		__try
		{
			err = c->SubmitExplicitTimingData();
		}
		__except ( CaptureVRFault( GetExceptionInformation() ) )
		{
			faulted = true;
			err = vr::VRCompositorError_RequestFailed;
		}
	}
	LeaveRuntimeCall( guard );
	return err;
}

void CallPostPresentHandoff( vr::IVRCompositor* c, bool guard, bool& faulted )
{
	faulted = false;
	EnterRuntimeCall( "IVRCompositor::PostPresentHandoff", guard );
	if ( !guard )
	{
		c->PostPresentHandoff();
	}
	else
	{
		__try
		{
			c->PostPresentHandoff();
		}
		__except ( CaptureVRFault( GetExceptionInformation() ) )
		{
			faulted = true;
		}
	}
	LeaveRuntimeCall( guard );
}

//-----------------------------------------------------------------------------
class OpenVRBackend : public IVRBackend
{
public:
	bool Init( const VRBackendSettings& settings ) override;
	void Shutdown() override;
	bool Update() override;

	const HmdPose& Hmd() const override { return m_hmd; }
	const VRInputState& Input() const override { return m_inputState; }

	const ControllerPose& Controller( int hand ) const override
	{
		return m_hands[( hand == kHandRight ) ? kHandRight : kHandLeft];
	}
	void RecommendedRenderTargetSize( unsigned int& w, unsigned int& h ) const override
	{
		w = m_recommendedW;
		h = m_recommendedH;
	}

	const ControllerPose& WeaponHand() const override
	{
		return m_hands[m_settings.leftHanded ? kHandLeft : kHandRight];
	}
	const ControllerPose& OffHand() const override
	{
		return m_hands[m_settings.leftHanded ? kHandRight : kHandLeft];
	}
	bool IsLeftHanded() const override { return m_settings.leftHanded; }
	bool ThumbsticksSwapped() const override
	{
		return m_settings.leftHanded != m_settings.swapThumbsticks;
	}
	// The clicks always travel with their sticks now (they are read per hand).
	bool StickClicksSwapped() const override { return ThumbsticksSwapped(); }
	const char* StickClickName( int hand ) const override
	{
		const int moveHand = ThumbsticksSwapped() ? kHandRight : kHandLeft;
		return hand == moveHand ? "recentre (double: VR menu)"
								: "flashlight (double: pause)";
	}
	bool IsReady() const override { return m_system != nullptr; }
	const char* Name() const override { return "OpenVR"; }
	const char* LastError() const override { return m_error; }

	bool CanSubmit() const override { return m_compositor != nullptr; }
	bool BeginFrame() override;
	void SetUseCompositorPoses( bool on ) override { m_useCompositorPoses = on; }
	bool HavePoses() const override { return m_haveRenderPoses; }
	void PredictionStats( float& mn, float& mx, float& avg ) const override
	{
		mn = ( m_predCount ? m_predMin : 0.0f );
		mx = ( m_predCount ? m_predMax : 0.0f );
		avg = ( m_predCount ? m_predSum / (float)m_predCount : 0.0f );
	}
	void PreSubmit() override;
	void PostSubmit() override;
	bool SubmitBothEyes( const VulkanTextureDesc& tex ) override;
	bool SubmitEye( int eye, const VulkanTextureDesc& tex, const EyeBounds& bounds ) override;
	bool SubmitPaused() const override;
	unsigned int HeadsetPutOnCount() const override { return m_putOnCount; }
	bool CheckOutputDevice( const VulkanTextureDesc& tex ) override;
	void LogSubmitSafety() override;
	unsigned long LastFaultTickMs() const override { return m_lastFaultMs; }
	const char* LastFaultWhere() const override { return m_lastFaultWhere; }
	bool Vibrate( int hand, float seconds, float frequency, float amplitude ) override;
	bool FingerCurl( int hand, float curl[5] ) const override;
	bool HapticsBound() const override
	{
		return m_input && m_actions.haptic != vr::k_ulInvalidActionHandle;
	}

	const EyeParams& GetEyeParams( int eye ) const override
	{
		return m_eyes[( eye == kEyeRight ) ? kEyeRight : kEyeLeft];
	}

private:
	float PredictedSecondsToPhotons();
	void LogHeadsetInfo();
	// Measures the lens mask so the prize is known before the machinery is
	// built. See the definition.
	void LogHiddenAreaMesh();
	void CacheEyeParams();

	EyeParams m_eyes[kEyeCount];
	ControllerPose m_hands[kHandCount];
	// Last reported reason a hand was or was not tracked, so the log can
	// report transitions rather than repeat itself. -1 = nothing said yet.
	int m_handWhy[kHandCount] = { -1, -1 };

	using PFN_InitInternal2 = uint32_t( VR_CALLTYPE* )( vr::EVRInitError*, vr::EVRApplicationType, const char* );
	using PFN_ShutdownInternal = void( VR_CALLTYPE* )();
	using PFN_GetGenericInterface = void*( VR_CALLTYPE* )( const char*, vr::EVRInitError* );
	using PFN_IsHmdPresent = bool( VR_CALLTYPE* )();
	using PFN_IsRuntimeInstalled = bool( VR_CALLTYPE* )();

	HMODULE m_dll = nullptr;
	PFN_InitInternal2 m_InitInternal2 = nullptr;
	PFN_ShutdownInternal m_ShutdownInternal = nullptr;
	PFN_GetGenericInterface m_GetGenericInterface = nullptr;
	PFN_IsHmdPresent m_IsHmdPresent = nullptr;
	PFN_IsRuntimeInstalled m_IsRuntimeInstalled = nullptr;

	vr::IVRSystem* m_system = nullptr;
	vr::IVRCompositor* m_compositor = nullptr;

	// ---- controller input --------------------------------------------------
	bool InitInput();
	void UpdateInput();

	vr::IVRInput* m_input = nullptr;
	vr::VRActionSetHandle_t m_actionSet = vr::k_ulInvalidActionSetHandle;
	VRInputState m_inputState;

	struct Actions
	{
		// PHYSICAL inputs, each bound on both hands and read per hand (the
		// per-hand DEVICE handles live in m_handSource, below). What a button
		// MEANS is decided in UpdateInput by role -- gun hand or off hand --
		// so left-handed play needs no second binding and no handle swapping.
		vr::VRActionHandle_t stick = vr::k_ulInvalidActionHandle;
		vr::VRActionHandle_t stickClick = vr::k_ulInvalidActionHandle;
		vr::VRActionHandle_t trigger = vr::k_ulInvalidActionHandle;
		vr::VRActionHandle_t grip = vr::k_ulInvalidActionHandle;
		vr::VRActionHandle_t buttonA = vr::k_ulInvalidActionHandle;   // lower: A / X
		vr::VRActionHandle_t buttonB = vr::k_ulInvalidActionHandle;   // upper: B / Y
		// Output, not input: one vibration action bound to both hands, aimed at
		// a hand per call by restricting it to that hand's input source.
		vr::VRActionHandle_t haptic = vr::k_ulInvalidActionHandle;
		vr::VRActionHandle_t skeleton[2] = { vr::k_ulInvalidActionHandle,
												vr::k_ulInvalidActionHandle };
	} m_actions;
	unsigned int m_hapticErrors = 0;
	mutable unsigned int m_curlFails[2] = { 0, 0 };
	mutable unsigned int m_curlOk[2] = { 0, 0 };

	// Which ACTION sits on each stick's click, discovered from the live
	// bindings rather than assumed. See DiscoverStickClicks.
	void DiscoverStickClicks();
	vr::VRActionHandle_t m_stickClick[2] = { vr::k_ulInvalidActionHandle,
				                                         vr::k_ulInvalidActionHandle };
	char m_stickClickName[2][32] = { "", "" };
	bool m_stickClicksResolved = false;

	// The two hands as INPUT SOURCES, indexed by kHandLeft / kHandRight.
	//
	// Device handles, not action handles. Passed as `ulRestrictedToDevice` to
	// ask "did THIS hand press it", which is how a control follows the weapon
	// hand without the binding file having to know which hand that is.
	// Invalid if the runtime would not give them, in which case the handed
	// reads fall back to either hand rather than to nothing.
	vr::VRInputValueHandle_t m_handSource[2] = { vr::k_ulInvalidInputValueHandle,
												 vr::k_ulInvalidInputValueHandle };

	// The runtime's recommended per-eye size, cached at startup so the mod can
	// report whether the launcher's -w/-h actually matched it.
	unsigned int m_recommendedW = 0;
	unsigned int m_recommendedH = 0;
	bool m_stickClicksLogged = false;
	unsigned int m_stickDiscoveryTries = 0;
	unsigned long long m_submitCount = 0;
	unsigned long long m_frameCount = 0;
	int m_submitErrorsLogged = 0;
	int m_waitErrorsLogged = 0;
	bool m_explicitTiming = false;

	// ---- THE COMPOSITOR'S OWN POSES, WHICH WERE BEING THROWN AWAY --------
	//
	// WaitGetPoses already returns renderPoses -- the poses the compositor has
	// predicted for the frame that is about to be drawn, on ITS cadence. They
	// were stack locals in BeginFrame and discarded, while Update() went and
	// asked for tracking a second time with a prediction interval of our own.
	//
	// Two routes to one quantity, and the wrong one was being rendered from.
	// That is lesson 25 in a new place, and here the second route is not merely
	// redundant, it is NOISY -- see PredictedSecondsToPhotons.
	vr::TrackedDevicePose_t m_renderPoses[vr::k_unMaxTrackedDeviceCount] = {};
	bool m_haveRenderPoses = false;
	bool m_useCompositorPoses = true;

	// Prediction-interval statistics, kept even when the compositor poses are
	// in use, because the SPREAD is the evidence for why this changed.
	float m_predMin = 1e9f, m_predMax = -1e9f, m_predSum = 0.0f;
	unsigned int m_predCount = 0;
	int m_timingErrorsLogged = 0;

	// ---- SUBMISSION SAFETY -- see PollSafetyState and OnVRFault ----------
	void PollSafetyState();
	void OnVRFault( const char* what );
	bool FaultPauseActive() const
	{
		return m_faultDisabled ||
			   ( m_faultPauseUntilMs && (LONG)( m_faultPauseUntilMs - GetTickCount() ) > 0 );
	}

	int m_activity = -2;             // last EDeviceActivityLevel read; -2 = never read
	int m_activityClass = -1;        // 0 in use, 1 idle, 2 standby, 3 unknown
	unsigned int m_putOnCount = 0;   // idle/standby -> in use transitions
	bool m_sawAwakeHmd = false;      // a non-standby level has been seen this session
	bool m_canRender = false;
	bool m_haveCanRender = false;
	bool m_standbyPaused = false;
	DWORD m_lastSafetyPollMs = 0;
	DWORD m_faultPauseUntilMs = 0;
	DWORD m_lastFaultMs = 0;
	char m_lastFaultWhere[320] = "";
	unsigned int m_faults = 0;
	bool m_faultDisabled = false;
	int m_gpuCheck = 0;              // 0 not yet, 1 same GPU, 2 MISMATCH, 3 inconclusive
	bool m_gpuMismatch = false;      // mismatch AND vr_submit_check_gpu: frames held back
	unsigned int m_notableEvents = 0;
	unsigned int m_waitErrorsBeat = 0;
	unsigned int m_submitErrorsBeat = 0;
	vr::EVRCompositorError m_lastWaitError = vr::VRCompositorError_None;
	vr::EVRCompositorError m_lastSubmitError = vr::VRCompositorError_None;
	vr::Compositor_CumulativeStats m_stats = {};
	vr::Compositor_CumulativeStats m_statsAtBeat = {};
	bool m_haveStats = false;
	DWORD m_lastStatsMs = 0;
	bool m_modulesLogged = false;
	VRBackendSettings m_settings;
	HmdPose m_hmd;
	char m_error[256] = "not initialised";
};

//-----------------------------------------------------------------------------
// openvr_api.dll: prefer the copy shipped beside the game so the mod is
// self-contained and version-stable, then fall back to the normal search path.
//-----------------------------------------------------------------------------
HMODULE LoadOpenVRDll()
{
	wchar_t path[MAX_PATH] = { 0 };
	if ( GetModuleFileNameW( NULL, path, MAX_PATH ) != 0 )
	{
		wchar_t* slash = wcsrchr( path, L'\\' );
		if ( slash )
		{
			wcscpy_s( slash + 1, MAX_PATH - ( slash + 1 - path ), L"openvr_api.dll" );
			HMODULE local = LoadLibraryW( path );
			if ( local )
			{
				Log( "openvr: loaded local openvr_api.dll" );
				return local;
			}
		}
	}

	HMODULE any = LoadLibraryW( L"openvr_api.dll" );
	if ( any )
		Log( "openvr: loaded openvr_api.dll from system search path" );
	return any;
}

bool OpenVRBackend::Init( const VRBackendSettings& settings )
{
	m_settings = settings;
	Log( "openvr: world scale = %.2f Source units per metre", m_settings.worldScale );

	m_dll = LoadOpenVRDll();
	if ( !m_dll )
	{
		strcpy_s( m_error, "openvr_api.dll not found -- copy the 32-bit one next to SinEpisodes.exe" );
		return false;
	}

	m_InitInternal2 = (PFN_InitInternal2)GetProcAddress( m_dll, "VR_InitInternal2" );
	m_ShutdownInternal = (PFN_ShutdownInternal)GetProcAddress( m_dll, "VR_ShutdownInternal" );
	m_GetGenericInterface = (PFN_GetGenericInterface)GetProcAddress( m_dll, "VR_GetGenericInterface" );
	m_IsHmdPresent = (PFN_IsHmdPresent)GetProcAddress( m_dll, "VR_IsHmdPresent" );
	m_IsRuntimeInstalled = (PFN_IsRuntimeInstalled)GetProcAddress( m_dll, "VR_IsRuntimeInstalled" );

	if ( !m_InitInternal2 || !m_GetGenericInterface || !m_ShutdownInternal )
	{
		strcpy_s( m_error, "openvr_api.dll is missing expected exports (wrong architecture?)" );
		return false;
	}

	if ( m_IsRuntimeInstalled && !m_IsRuntimeInstalled() )
	{
		strcpy_s( m_error, "no OpenVR runtime installed" );
		return false;
	}
	if ( m_IsHmdPresent && !m_IsHmdPresent() )
	{
		strcpy_s( m_error, "no HMD detected" );
		return false;
	}

	// Submitting frames requires being the scene application. When we are not
	// submitting, _Other avoids the compositor flagging us unresponsive for
	// never producing a frame.
	const vr::EVRApplicationType appType =
		m_settings.sceneApp ? vr::VRApplication_Scene : vr::VRApplication_Other;
	Log( "openvr: initialising as %s",
		 m_settings.sceneApp ? "VRApplication_Scene" : "VRApplication_Other" );

	vr::EVRInitError err = vr::VRInitError_None;
	m_InitInternal2( &err, appType, nullptr );
	if ( err != vr::VRInitError_None )
	{
		_snprintf_s( m_error, sizeof( m_error ), _TRUNCATE,
					 "VR_InitInternal2 failed: %s (EVRInitError %d)",
					 InitErrorName( err ), (int)err );
		return false;
	}

	m_system = (vr::IVRSystem*)m_GetGenericInterface( vr::IVRSystem_Version, &err );
	if ( !m_system || err != vr::VRInitError_None )
	{
		_snprintf_s( m_error, sizeof( m_error ), _TRUNCATE,
					 "%s unavailable: %s (%d) -- SteamVR may be older than this SDK",
					 vr::IVRSystem_Version, InitErrorName( err ), (int)err );
		m_ShutdownInternal();
		m_system = nullptr;
		return false;
	}

	// The compositor is a separate interface and is only useful to a scene app.
	if ( m_settings.sceneApp )
	{
		vr::EVRInitError cerr = vr::VRInitError_None;
		m_compositor = (vr::IVRCompositor*)m_GetGenericInterface( vr::IVRCompositor_Version, &cerr );
		if ( !m_compositor )
			LogError( "openvr: %s unavailable: %s (%d) -- cannot submit frames",
					  vr::IVRCompositor_Version, InitErrorName( cerr ), (int)cerr );
		else
		{
			Log( "openvr: compositor ready (%s)", vr::IVRCompositor_Version );

			// Vulkan requires this. Without it the runtime accesses the Vulkan
			// queue from inside WaitGetPoses, on the render thread, while DXVK's
			// submit thread is using the same externally-synchronised VkQueue.
			// openvr.h:3832 -- with Explicit_ApplicationPerformsPostPresentHandoff
			// "WaitGetPoses is guaranteed not to access the queue", provided we
			// call PostPresentHandoff ourselves, which PostSubmit does.
			m_compositor->SetExplicitTimingMode(
				vr::VRCompositorTimingMode_Explicit_ApplicationPerformsPostPresentHandoff );
			m_explicitTiming = true;
			Log( "openvr: explicit timing mode enabled (app performs post-present handoff)" );
			Log( "openvr: submission safety -- pause on headset standby %s, guard "
				 "runtime calls %s, GPU check %s (vr_pause_submit_on_standby / "
				 "vr_submit_guard / vr_submit_check_gpu)",
				 m_settings.pauseSubmitOnStandby ? "ON" : "off",
				 m_settings.guardSubmit ? "ON" : "off",
				 m_settings.checkOutputDevice ? "ON" : "off" );
		}
	}

	strcpy_s( m_error, "none" );
	Log( "openvr: initialised, %s", vr::IVRSystem_Version );
	LogHeadsetInfo();
	CacheEyeParams();

	// Non-fatal on purpose: head tracking and stereo are worth having even with
	// no controllers bound, so a missing manifest degrades to "no controller
	// input" rather than "no VR".
	if ( m_settings.controllerInput )
		InitInput();
	else
		Log( "openvr: controller input disabled by config" );

	return true;
}

//-----------------------------------------------------------------------------
// Eye frustums and offsets are fixed for a given headset and IPD setting, so
// they are read once rather than every frame.
//-----------------------------------------------------------------------------
void OpenVRBackend::CacheEyeParams()
{
	uint32_t w = 0, h = 0;
	m_system->GetRecommendedRenderTargetSize( &w, &h );

	// Reported, not applied. The eye surfaces are created to match the game's
	// BACKBUFFER exactly (see StereoRenderer::CreateEyeSurfaces), so the per-eye
	// resolution is the game's window resolution and nothing here can change it.
	//
	// There used to be a `render_scale` setting that computed a size from this
	// recommendation. It was dead: the value it produced had no call sites, so
	// the only thing it changed was a log line claiming a resolution the mod was
	// not rendering at. Removed rather than left to mislead -- the real lever is
	// the game's -w/-h, and the aspect worth matching is this one.
	Log( "openvr: runtime recommends %ux%u per eye (aspect %.3f). Actual per-eye "
		 "resolution is the game's window size -- set it with -w/-h, and match "
		 "this aspect to stop the frustum extension cropping what you render.",
		 w, h, h > 0 ? (float)w / (float)h : 0.0f );

	for ( int eye = 0; eye < kEyeCount; ++eye )
	{
		vr::EVREye vrEye = ( eye == kEyeLeft ) ? vr::Eye_Left : vr::Eye_Right;
		EyeParams& p = m_eyes[eye];

		m_system->GetProjectionRaw( vrEye, &p.tanLeft, &p.tanRight, &p.tanTop, &p.tanBottom );

		vr::HmdMatrix34_t eyeToHead = m_system->GetEyeToHeadTransform( vrEye );

		// Column 3 is the eye's translation from head centre, in metres.
		// OpenVR eye space is +X right, +Y up, +Z back, matching Source's view
		// space basis, so these need scaling but no reordering.
		p.offsetRight = eyeToHead.m[0][3] * m_settings.worldScale;
		p.offsetUp    = eyeToHead.m[1][3] * m_settings.worldScale;
		p.offsetBack  = eyeToHead.m[2][3] * m_settings.worldScale;

		// The 3x3 rotation, which this used to throw away. Reusing
		// MatrixToSourcePose means no new sign conventions to get wrong: the
		// eye-to-head transform is in the same OpenVR head space as a tracking
		// pose, and an identity rotation yields exactly (0,0,0) through it.
		QAngle eyeAngles = { 0.0f, 0.0f, 0.0f };
		Vector ignored = { 0.0f, 0.0f, 0.0f };
		MatrixToSourcePose( eyeToHead, m_settings.worldScale, eyeAngles, ignored );

		p.pitchOffset = eyeAngles.x;
		p.yawOffset   = eyeAngles.y;
		p.rollOffset  = eyeAngles.z;

		// ---- TWO DIFFERENT THINGS LIVE IN THIS ROTATION -----------------
		//
		// The original reading was that a non-identity eye rotation means a
		// deliberately CANTED panel -- Pimax, StarVR, some Bigscreen Beyond
		// configurations. A Reverb G2 proved that wrong on 2026-08-24: it
		// reports pitch=0.02 yaw=0.11 roll=-0.08, which is not a cant. It is
		// per-device FACTORY CALIBRATION, and WMR headsets all carry some.
		//
		// Applying it is correct either way -- the runtime is stating how the
		// eye is oriented and there is no reason to argue -- so kCantEpsilon
		// stays where it is and the rotation is still used.
		//
		// What was wrong was the REPORT. Anything over a tenth of a degree
		// raised a warning saying the path had never been validated and to
		// suspect it if the eyes did not fuse, which for a tenth of a degree is
		// alarm about nothing. Below kCantVisible it is now stated as the
		// calibration it is.
		constexpr float kCantEpsilon = 0.1f;
		p.canted = ( fabsf( p.pitchOffset ) > kCantEpsilon )
				|| ( fabsf( p.yawOffset )   > kCantEpsilon )
				|| ( fabsf( p.rollOffset )  > kCantEpsilon );

		// Where a rotation stops being calibration and starts being geometry
		// worth looking at. A real canted design is several degrees; nothing
		// under a degree changes what the player sees.
		constexpr float kCantVisible = 1.0f;
		const bool cantIsLarge = ( fabsf( p.pitchOffset ) > kCantVisible )
							  || ( fabsf( p.yawOffset )   > kCantVisible )
							  || ( fabsf( p.rollOffset )  > kCantVisible );

		p.valid = true;

		Log( "openvr: eye %d tan(l=%.4f r=%.4f t=%.4f b=%.4f) offset(right=%.2f up=%.2f back=%.2f units)",
			 eye, p.tanLeft, p.tanRight, p.tanTop, p.tanBottom,
			 p.offsetRight, p.offsetUp, p.offsetBack );

		if ( p.canted && cantIsLarge )
			LogWarn( "openvr: eye %d has a CANTED display: pitch=%.2f yaw=%.2f roll=%.2f "
					 "degrees from head-forward. Per-eye view angles are applied for this, "
					 "but the composition is additive and has only been exercised at a "
					 "fraction of a degree -- if the two eyes do not fuse, this is the "
					 "first thing to suspect.",
					 eye, p.pitchOffset, p.yawOffset, p.rollOffset );
		else if ( p.canted )
			Log( "openvr: eye %d carries a small per-eye rotation: pitch=%.2f yaw=%.2f "
				 "roll=%.2f degrees. That is factory CALIBRATION, not a canted panel -- "
				 "normal on WMR headsets, applied, and far too small to see. Confirmed "
				 "fusing on a Reverb G2.",
				 eye, p.pitchOffset, p.yawOffset, p.rollOffset );
		else
			Log( "openvr: eye %d display is parallel to head-forward (no cant)", eye );
	}

	// IPD is the horizontal separation of the two eyes.
	float ipdUnits = m_eyes[kEyeRight].offsetRight - m_eyes[kEyeLeft].offsetRight;
	Log( "openvr: IPD = %.2f Source units (%.1f mm at %.2f units/m)",
		 ipdUnits, ipdUnits / m_settings.worldScale * 1000.0f, m_settings.worldScale );
}

bool OpenVRBackend::SubmitEye( int eye, const VulkanTextureDesc& tex, const EyeBounds& bounds )
{
	if ( !m_compositor || SubmitPaused() )
		return false;

	vr::VRVulkanTextureData_t vkData;
	memcpy( &vkData, &tex, sizeof( vkData ) );

	vr::Texture_t texture;
	texture.handle = &vkData;
	texture.eType = vr::TextureType_Vulkan;
	texture.eColorSpace = vr::ColorSpace_Auto;

	vr::VRTextureBounds_t vrBounds;
	vrBounds.uMin = bounds.uMin;
	vrBounds.vMin = bounds.vMin;
	vrBounds.uMax = bounds.uMax;
	vrBounds.vMax = bounds.vMax;

	static bool loggedBounds = false;
	if ( !loggedBounds )
	{
		Log( "openvr: eye %d bounds u[%.4f..%.4f] v[%.4f..%.4f]",
			 eye, bounds.uMin, bounds.uMax, bounds.vMin, bounds.vMax );
		if ( eye == kEyeRight )
			loggedBounds = true;
	}

	vr::EVREye vrEye = ( eye == kEyeRight ) ? vr::Eye_Right : vr::Eye_Left;
	const char* call = ( eye == kEyeRight ) ? "IVRCompositor::Submit (right eye)"
											: "IVRCompositor::Submit (left eye)";
	bool faulted = false;
	vr::EVRCompositorError err = CallSubmit( m_compositor, call, m_settings.guardSubmit,
											 vrEye, &texture, &vrBounds, faulted );
	if ( faulted )
	{
		OnVRFault( call );
		return false;
	}

	// AlreadySubmitted is not a failure. It means this compositor frame has
	// already taken an image for this eye, which happens whenever Present runs
	// more than once per WaitGetPoses. Reporting it as failure made the caller's
	// consecutive-failure safety counter trip on entirely healthy frames.
	if ( err == vr::VRCompositorError_AlreadySubmitted )
		return true;

	if ( err != vr::VRCompositorError_None )
	{
		++m_submitErrorsBeat;
		m_lastSubmitError = err;
		if ( m_submitErrorsLogged < 10 )
		{
			LogError( "openvr: SubmitEye(%d) failed: %s (%d) image=%llu %ux%u fmt=%u",
					  eye, CompositorErrorName( err ), (int)err,
					  (unsigned long long)tex.image, tex.width, tex.height, tex.format );
			if ( ++m_submitErrorsLogged == 10 )
				LogError( "openvr: further Submit errors suppressed" );
		}
		return false;
	}

	if ( eye == kEyeRight )
	{
		++m_submitCount;
		if ( m_submitCount == 1 )
		{
			Log( "openvr: first successful stereo pair submitted (%ux%u)",
				 tex.width, tex.height );

			// Now rather than at startup: the driver and vrclient.dll only load
			// once frames flow, and a fault inside them is a question about
			// exactly these versions.
			if ( !m_modulesLogged )
			{
				m_modulesLogged = true;
				Log( "openvr: modules on the VR path:" );
				DescribeVRModules( Log );
			}
		}
	}
	return true;
}

//-----------------------------------------------------------------------------
const char* CompositorErrorName( vr::EVRCompositorError e )
{
	switch ( e )
	{
		case vr::VRCompositorError_None:                   return "None";
		case vr::VRCompositorError_RequestFailed:          return "RequestFailed";
		case vr::VRCompositorError_IncompatibleVersion:    return "IncompatibleVersion";
		case vr::VRCompositorError_DoNotHaveFocus:         return "DoNotHaveFocus";
		case vr::VRCompositorError_InvalidTexture:         return "InvalidTexture";
		case vr::VRCompositorError_IsNotSceneApplication:  return "IsNotSceneApplication";
		case vr::VRCompositorError_TextureIsOnWrongDevice: return "TextureIsOnWrongDevice";
		case vr::VRCompositorError_TextureUsesUnsupportedFormat: return "TextureUsesUnsupportedFormat";
		case vr::VRCompositorError_SharedTexturesNotSupported: return "SharedTexturesNotSupported";
		case vr::VRCompositorError_IndexOutOfRange:        return "IndexOutOfRange";
		case vr::VRCompositorError_AlreadySubmitted:       return "AlreadySubmitted";
		case vr::VRCompositorError_InvalidBounds:          return "InvalidBounds";
		case vr::VRCompositorError_AlreadySet:             return "AlreadySet";
		default:                                           return "<unmapped>";
	}
}

//-----------------------------------------------------------------------------
// Enter the compositor's frame loop. Blocks until it is time to render.
//-----------------------------------------------------------------------------
bool OpenVRBackend::BeginFrame()
{
	// Not while recovering from a caught fault: if it was THIS call that
	// faulted, calling it again next frame is the likeliest way to fault again.
	if ( !m_compositor || FaultPauseActive() )
		return false;

	vr::TrackedDevicePose_t renderPoses[vr::k_unMaxTrackedDeviceCount];
	vr::TrackedDevicePose_t gamePoses[vr::k_unMaxTrackedDeviceCount];

	bool faulted = false;
	vr::EVRCompositorError err = CallWaitGetPoses( m_compositor, m_settings.guardSubmit,
												   renderPoses, gamePoses, faulted );

	++m_frameCount;

	if ( faulted )
	{
		OnVRFault( "IVRCompositor::WaitGetPoses" );
		return false;
	}

	if ( err != vr::VRCompositorError_None )
	{
		++m_waitErrorsBeat;
		m_lastWaitError = err;
		if ( m_waitErrorsLogged < 10 )
		{
			LogError( "openvr: WaitGetPoses failed: %s (%d)", CompositorErrorName( err ), (int)err );
			if ( ++m_waitErrorsLogged == 10 )
				LogError( "openvr: further WaitGetPoses errors suppressed" );
		}
		return false;
	}

	// Keep them. WaitGetPoses runs at Present, so what it returns is predicted
	// for the NEXT frame to be drawn -- which is exactly the frame Update()
	// composes at the top of the following Apply(). The pairing is correct as
	// it stands; the poses simply were never carried across.
	memcpy( m_renderPoses, renderPoses, sizeof( m_renderPoses ) );
	m_haveRenderPoses = true;

	if ( m_frameCount == 1 )
		Log( "openvr: entered compositor frame loop -- scene focus should now transfer" );

	return true;
}

//-----------------------------------------------------------------------------
// Explicit timing handshake. Both of these touch the Vulkan queue, so they must
// run inside the same queue lock as the submits themselves.
//-----------------------------------------------------------------------------
void OpenVRBackend::PreSubmit()
{
	if ( !m_compositor || !m_explicitTiming || SubmitPaused() )
		return;

	bool faulted = false;
	vr::EVRCompositorError err =
		CallSubmitExplicitTimingData( m_compositor, m_settings.guardSubmit, faulted );
	if ( faulted )
	{
		OnVRFault( "IVRCompositor::SubmitExplicitTimingData" );
		return;
	}
	if ( err != vr::VRCompositorError_None && m_timingErrorsLogged < 5 )
	{
		LogError( "openvr: SubmitExplicitTimingData failed: %s (%d)",
				  CompositorErrorName( err ), (int)err );
		++m_timingErrorsLogged;
	}
}

void OpenVRBackend::PostSubmit()
{
	// Not after a fault earlier in this frame: what the queue holds then is
	// unknown, and the next frame starts the handshake over.
	if ( !m_compositor || !m_explicitTiming || SubmitPaused() )
		return;

	// Mandatory in this mode -- the runtime is relying on us to do it.
	bool faulted = false;
	CallPostPresentHandoff( m_compositor, m_settings.guardSubmit, faulted );
	if ( faulted )
		OnVRFault( "IVRCompositor::PostPresentHandoff" );
}

//-----------------------------------------------------------------------------
// Hands one Vulkan image to both eyes.
//
// VulkanTextureDesc is laid out to match vr::VRVulkanTextureData_t exactly, so
// this is a straight reinterpret rather than a field-by-field copy -- the
// static_assert below is what keeps that honest.
//-----------------------------------------------------------------------------
bool OpenVRBackend::SubmitBothEyes( const VulkanTextureDesc& tex )
{
	static_assert( sizeof( VulkanTextureDesc ) == sizeof( vr::VRVulkanTextureData_t ),
				   "VulkanTextureDesc must match vr::VRVulkanTextureData_t" );

	if ( !m_compositor || SubmitPaused() )
		return false;

	if ( tex.image == 0 || tex.device == nullptr || tex.queue == nullptr )
	{
		LogWarn( "openvr: refusing to submit an incomplete texture desc" );
		return false;
	}

	vr::VRVulkanTextureData_t vkData;
	memcpy( &vkData, &tex, sizeof( vkData ) );

	vr::Texture_t texture;
	texture.handle = &vkData;
	texture.eType = vr::TextureType_Vulkan;
	texture.eColorSpace = vr::ColorSpace_Auto;

	// Whole image to each eye. Stereo will replace this with per-eye textures.
	bool faulted = false;
	vr::EVRCompositorError le = CallSubmit( m_compositor, "IVRCompositor::Submit (mono, left)",
											m_settings.guardSubmit, vr::Eye_Left, &texture,
											nullptr, faulted );
	vr::EVRCompositorError re = vr::VRCompositorError_RequestFailed;
	if ( !faulted )
		re = CallSubmit( m_compositor, "IVRCompositor::Submit (mono, right)",
						 m_settings.guardSubmit, vr::Eye_Right, &texture, nullptr, faulted );
	if ( faulted )
	{
		OnVRFault( "IVRCompositor::Submit (mono)" );
		return false;
	}

	++m_submitCount;

	if ( le != vr::VRCompositorError_None || re != vr::VRCompositorError_None )
	{
		// A failing submit fails every frame; logging all of them would bury
		// everything else in the file.
		if ( m_submitErrorsLogged < 10 )
		{
			LogError( "openvr: Submit failed left=%s(%d) right=%s(%d) image=%llu %ux%u fmt=%u samples=%u",
					  CompositorErrorName( le ), (int)le,
					  CompositorErrorName( re ), (int)re,
					  (unsigned long long)tex.image,
					  tex.width, tex.height, tex.format, tex.sampleCount );
			if ( ++m_submitErrorsLogged == 10 )
				LogError( "openvr: further Submit errors suppressed" );
		}
		return false;
	}

	if ( m_submitCount == 1 )
		Log( "openvr: first successful Submit -- image=%llu %ux%u fmt=%u samples=%u",
			 (unsigned long long)tex.image, tex.width, tex.height,
			 tex.format, tex.sampleCount );

	LogTrace( "openvr: submitted frame %llu", m_submitCount );
	return true;
}

void OpenVRBackend::LogHeadsetInfo()
{
	char buf[256] = { 0 };
	vr::ETrackedPropertyError perr = vr::TrackedProp_Success;

	m_system->GetStringTrackedDeviceProperty( vr::k_unTrackedDeviceIndex_Hmd,
											  vr::Prop_TrackingSystemName_String,
											  buf, sizeof( buf ), &perr );
	Log( "openvr: tracking system = %s", perr == vr::TrackedProp_Success ? buf : "?" );

	m_system->GetStringTrackedDeviceProperty( vr::k_unTrackedDeviceIndex_Hmd,
											  vr::Prop_ModelNumber_String,
											  buf, sizeof( buf ), &perr );
	Log( "openvr: headset = %s", perr == vr::TrackedProp_Success ? buf : "?" );

	uint32_t w = 0, h = 0;
	m_system->GetRecommendedRenderTargetSize( &w, &h );
	m_recommendedW = w;
	m_recommendedH = h;
	Log( "openvr: recommended per-eye render target = %ux%u", w, h );

	float hz = m_system->GetFloatTrackedDeviceProperty( vr::k_unTrackedDeviceIndex_Hmd,
														vr::Prop_DisplayFrequency_Float, &perr );
	Log( "openvr: display frequency = %.2f Hz", hz );

	LogHiddenAreaMesh();
}

//-----------------------------------------------------------------------------
// How much of each eye texture is behind the lens mask?
//
// The runtime knows which pixels of the render target the player CANNOT see --
// the corners, cut off by the lens. Drawing them is pure waste, and the usual
// VR optimisation is to write that mesh into the depth buffer before the scene
// so the GPU rejects those fragments early.
//
// This measures the prize before anyone builds the machinery, because the
// machinery is not free: it means writing depth mid-frame, on a device the
// engine owns, and stopping the engine clearing it afterwards. Worth doing for
// 15% of the fill; not worth doing for 2%, and not worth doing at all if the
// frame turns out to be CPU-bound, where saving fragments buys nothing.
//
// Read-only and costs one call per eye at startup.
//-----------------------------------------------------------------------------
void OpenVRBackend::LogHiddenAreaMesh()
{
	if ( !m_system )
		return;

	for ( int e = 0; e < 2; ++e )
	{
		const vr::EVREye eye = ( e == 0 ) ? vr::Eye_Left : vr::Eye_Right;
		vr::HiddenAreaMesh_t mesh =
			m_system->GetHiddenAreaMesh( eye, vr::k_eHiddenAreaMesh_Standard );

		if ( mesh.unTriangleCount == 0 || mesh.pVertexData == nullptr )
		{
			Log( "openvr: hidden area mesh -- %s eye reports NONE. Nothing to "
				 "reclaim here; this headset either has no lens mask or the "
				 "runtime does not expose one.", e == 0 ? "left" : "right" );
			continue;
		}

		// The vertices are in render-target UV space, so the summed triangle
		// area IS the fraction of the eye texture that is never seen.
		double area = 0.0;
		for ( uint32_t t = 0; t < mesh.unTriangleCount; ++t )
		{
			const vr::HmdVector2_t& a = mesh.pVertexData[t * 3 + 0];
			const vr::HmdVector2_t& b = mesh.pVertexData[t * 3 + 1];
			const vr::HmdVector2_t& c = mesh.pVertexData[t * 3 + 2];
			const double cross = ( (double)b.v[0] - a.v[0] ) * ( (double)c.v[1] - a.v[1] )
							   - ( (double)c.v[0] - a.v[0] ) * ( (double)b.v[1] - a.v[1] );
			area += ( cross < 0.0 ? -cross : cross ) * 0.5;
		}

		Log( "openvr: hidden area mesh -- %s eye, %u triangles covering %.1f%% "
			 "of the eye texture. That is the CEILING on what a depth-prepass "
			 "mask could save, and only if the frame is fill-bound.",
			 e == 0 ? "left" : "right", mesh.unTriangleCount, area * 100.0 );
	}
}

//-----------------------------------------------------------------------------
// Standard photon prediction: how far ahead of now the pose should be sampled
// so it is correct at the moment the light actually reaches the eye.
//-----------------------------------------------------------------------------
float OpenVRBackend::PredictedSecondsToPhotons()
{
	vr::ETrackedPropertyError perr = vr::TrackedProp_Success;

	float displayHz = m_system->GetFloatTrackedDeviceProperty(
		vr::k_unTrackedDeviceIndex_Hmd, vr::Prop_DisplayFrequency_Float, &perr );
	if ( perr != vr::TrackedProp_Success || displayHz <= 1.0f )
		return 0.016f; // sane fallback rather than a divide by zero

	float frameDuration = 1.0f / displayHz;

	float secondsSinceVsync = 0.0f;
	m_system->GetTimeSinceLastVsync( &secondsSinceVsync, nullptr );

	float vsyncToPhotons = m_system->GetFloatTrackedDeviceProperty(
		vr::k_unTrackedDeviceIndex_Hmd, vr::Prop_SecondsFromVsyncToPhotons_Float, &perr );
	if ( perr != vr::TrackedProp_Success )
		vsyncToPhotons = 0.0f;

	return frameDuration - secondsSinceVsync + vsyncToPhotons;
}

//-----------------------------------------------------------------------------
// Controller input, via OpenVR's action system.
//
// Actions rather than raw buttons because that is the only way SteamVR will let
// a player rebind anything -- the manifest is what populates the controller
// binding UI. It also means one mapping works across wands, Touch, Index and
// Cosmos without the mod knowing which is attached.
//
// The manifest is loaded from `actions\` beside the exe. SetActionManifestPath
// wants an absolute path and must be called before the first UpdateActionState,
// so this runs during Init.
//-----------------------------------------------------------------------------
bool OpenVRBackend::InitInput()
{
	if ( !m_GetGenericInterface )
		return false;

	vr::EVRInitError err = vr::VRInitError_None;
	m_input = (vr::IVRInput*)m_GetGenericInterface( vr::IVRInput_Version, &err );
	if ( !m_input || err != vr::VRInitError_None )
	{
		LogWarn( "openvr: IVRInput unavailable (%s) -- controller input disabled",
				 InitErrorName( err ) );
		m_input = nullptr;
		return false;
	}

	// <exe dir>\actions\sinvr_actions.json
	wchar_t exe[MAX_PATH] = { 0 };
	GetModuleFileNameW( NULL, exe, MAX_PATH );
	wchar_t* slash = wcsrchr( exe, L'\\' );
	if ( slash )
		*( slash + 1 ) = 0;

	wchar_t manifestW[MAX_PATH] = { 0 };
	wcscpy_s( manifestW, MAX_PATH, exe );
	wcscat_s( manifestW, MAX_PATH, L"actions\\sinvr_actions.json" );

	if ( GetFileAttributesW( manifestW ) == INVALID_FILE_ATTRIBUTES )
	{
		LogWarn( "openvr: no action manifest at %S -- controller input disabled. "
				 "Copy the mod's actions\\ folder next to the exe.", manifestW );
		m_input = nullptr;
		return false;
	}

	char manifest[MAX_PATH * 2] = { 0 };
	WideCharToMultiByte( CP_UTF8, 0, manifestW, -1, manifest, sizeof( manifest ), NULL, NULL );

	vr::EVRInputError ie = m_input->SetActionManifestPath( manifest );
	if ( ie != vr::VRInputError_None )
	{
		LogWarn( "openvr: SetActionManifestPath failed (%d) for %s", (int)ie, manifest );
		m_input = nullptr;
		return false;
	}

	ie = m_input->GetActionSetHandle( "/actions/sinvr", &m_actionSet );
	if ( ie != vr::VRInputError_None || m_actionSet == vr::k_ulInvalidActionSetHandle )
	{
		LogWarn( "openvr: GetActionSetHandle(/actions/sinvr) failed (%d)", (int)ie );
		m_input = nullptr;
		return false;
	}

	// A handle that fails to resolve stays invalid and its action simply never
	// fires, so one typo in the manifest costs that action and nothing else.
	struct { const char* path; vr::VRActionHandle_t* out; } wanted[] = {
		{ "/actions/sinvr/in/Stick",      &m_actions.stick },
		{ "/actions/sinvr/in/StickClick", &m_actions.stickClick },
		{ "/actions/sinvr/in/Trigger",    &m_actions.trigger },
		{ "/actions/sinvr/in/Grip",       &m_actions.grip },
		{ "/actions/sinvr/in/ButtonA",    &m_actions.buttonA },
		{ "/actions/sinvr/in/ButtonB",    &m_actions.buttonB },
	};

	int failed = 0;
	for ( const auto& w : wanted )
	{
		if ( m_input->GetActionHandle( w.path, w.out ) != vr::VRInputError_None ||
			 *w.out == vr::k_ulInvalidActionHandle )
		{
			LogWarn( "openvr: action handle failed for %s", w.path );
			++failed;
		}
	}

	// ---- THE TWO HANDS, AS INPUT SOURCES -----------------------------------
	//
	// Not action handles -- DEVICE handles. Passing one to GetDigitalActionData
	// as `ulRestrictedToDevice` asks "is this action active ON THIS HAND", which
	// is the question a handed control actually poses.
	//
	// This is what the grip needed all along. The old answer was to mirror two
	// action HANDLES by handedness, which meant a static binding file had to
	// carry the same control twice under two names -- and when one of those
	// names lost its binding, the mirror swapped in a dead action and the
	// holsters died silently. Restricting by device asks the runtime instead of
	// encoding the answer, so there is nothing to fall out of step.
	if ( m_input->GetInputSourceHandle( "/user/hand/left", &m_handSource[kHandLeft] )
			 != vr::VRInputError_None ||
		 m_input->GetInputSourceHandle( "/user/hand/right", &m_handSource[kHandRight] )
			 != vr::VRInputError_None )
	{
		m_handSource[kHandLeft] = vr::k_ulInvalidInputValueHandle;
		m_handSource[kHandRight] = vr::k_ulInvalidInputValueHandle;
		LogWarn( "openvr: per-hand input sources unavailable -- the holster grip "
				 "will answer to EITHER hand rather than the weapon hand" );
	}

	Log( "openvr: input ready, %d/%d actions bound from %s",
		 (int)( sizeof( wanted ) / sizeof( wanted[0] ) ) - failed,
		 (int)( sizeof( wanted ) / sizeof( wanted[0] ) ), manifest );

	// Haptics, separately: an older actions\ folder copied over a newer mod has
	// no output action, and that must cost the rumble and nothing else.
	if ( m_input->GetActionHandle( "/actions/sinvr/out/Haptic", &m_actions.haptic )
			 != vr::VRInputError_None ||
		 m_actions.haptic == vr::k_ulInvalidActionHandle )
	{
		m_actions.haptic = vr::k_ulInvalidActionHandle;
		LogWarn( "openvr: no haptic action in the manifest -- controller vibration is OFF. "
				 "Copy the mod's actions\\ folder over the old one." );
	}
	else
	{
		Log( "openvr: haptics ready (/actions/sinvr/out/Haptic, both hands)" );
	}

	// Hand skeletons, for finger curl -- separate too, for the same reason.
	const char* skel[2] = { "/actions/sinvr/in/HandSkeletonLeft",
							"/actions/sinvr/in/HandSkeletonRight" };
	int skelBound = 0;
	for ( int h = 0; h < 2; ++h )
	{
		if ( m_input->GetActionHandle( skel[h], &m_actions.skeleton[h] ) != vr::VRInputError_None )
			m_actions.skeleton[h] = vr::k_ulInvalidActionHandle;
		if ( m_actions.skeleton[h] != vr::k_ulInvalidActionHandle )
			++skelBound;
	}
	if ( skelBound == 2 )
		Log( "openvr: hand skeletons ready (finger curl, both hands)" );
	else
		LogWarn( "openvr: no hand skeleton actions in the manifest -- Blade's fingers stay "
				 "open. Copy the mod's actions\\ folder over the old one." );
	return true;
}

//-----------------------------------------------------------------------------
// Finger curl from the skeletal SUMMARY, not the bone transforms: five numbers
// are all a hand on someone else's skeleton can use. FromAnimation, because
// every controller supplies it (wands animate it from grip and trigger);
// FromDevice is Knuckles-only.
//-----------------------------------------------------------------------------
bool OpenVRBackend::FingerCurl( int hand, float curl[5] ) const
{
	const int h = ( hand == kHandRight ) ? 1 : 0;
	if ( !m_input || m_actions.skeleton[h] == vr::k_ulInvalidActionHandle )
		return false;
	// Why a read failed, the first few times per hand: an inactive action means
	// SteamVR's binding for this game has no skeleton in it (a custom binding
	// saved before the skeleton existed wins over the mod's default); an error
	// code means the request itself is wrong.
	const auto why = [&]( const char* what, int err, bool active ) {
		if ( m_curlFails[h]++ < 3 )
			LogWarn( "openvr: finger curl, %s hand: %s (error %d, active %d)%s",
					 h ? "right" : "left", what, err, active ? 1 : 0,
					 ( !err && !active ) ? " -- the binding SteamVR loaded for this game has no "
										   "hand skeleton; reset it to the default"
										 : "" );
	};
	vr::InputSkeletalActionData_t a = {};
	const vr::EVRInputError ea =
		m_input->GetSkeletalActionData( m_actions.skeleton[h], &a, sizeof( a ) );
	if ( ea != vr::VRInputError_None || !a.bActive )
	{
		why( "skeleton action not usable", (int)ea, a.bActive );
		return false;
	}
	vr::VRSkeletalSummaryData_t s = {};
	const vr::EVRInputError es = m_input->GetSkeletalSummaryData(
		m_actions.skeleton[h], vr::VRSummaryType_FromAnimation, &s );
	if ( es != vr::VRInputError_None )
	{
		why( "summary read failed", (int)es, true );
		return false;
	}
	if ( m_curlOk[h]++ == 0 )
		Log( "openvr: finger curl, %s hand: first read OK", h ? "right" : "left" );
	for ( int f = 0; f < 5; ++f )
		curl[f] = s.flFingerCurl[f];
	return true;
}

//-----------------------------------------------------------------------------
// One pulse on one hand. The action is bound to BOTH hands' haptic outputs, so
// restricting it to a hand's input source is what picks the hand -- the same
// device-restriction the grip reads use. With no per-hand sources the pulse
// would go to both hands, which is wrong for a gun, so it is dropped instead.
//-----------------------------------------------------------------------------
bool OpenVRBackend::Vibrate( int hand, float seconds, float frequency, float amplitude )
{
	if ( !HapticsBound() || seconds <= 0.0f || amplitude <= 0.0f )
		return false;

	const vr::VRInputValueHandle_t source =
		m_handSource[( hand == kHandRight ) ? kHandRight : kHandLeft];
	if ( source == vr::k_ulInvalidInputValueHandle )
		return false;

	if ( amplitude > 1.0f )
		amplitude = 1.0f;

	const vr::EVRInputError e = m_input->TriggerHapticVibrationAction(
		m_actions.haptic, 0.0f, seconds, frequency, amplitude, source );
	if ( e != vr::VRInputError_None )
	{
		if ( m_hapticErrors++ < 5 )
			LogWarn( "openvr: TriggerHapticVibrationAction failed (%d) on the %s hand",
					 (int)e, hand == kHandRight ? "right" : "left" );
		return false;
	}
	return true;
}

//-----------------------------------------------------------------------------
// Is every physical action bound in the profile SteamVR loaded? Deferred,
// never refused: bindings arrive a few frames after the manifest, so this
// retries until the runtime answers and then reports once. An unbound action
// is a dead button -- it once cost the holsters silently -- so it is named.
void OpenVRBackend::DiscoverStickClicks()
{
	if ( m_stickClicksResolved || !m_input )
		return;
	if ( ++m_stickDiscoveryTries > 900 )
	{
		m_stickClicksResolved = true;
		Log( "bindings: SteamVR never reported the bindings -- not checked" );
		return;
	}
	struct Named
	{
		const char* name;
		vr::VRActionHandle_t handle;
	};
	const Named all[] = {
		{ "Stick", m_actions.stick },       { "StickClick", m_actions.stickClick },
		{ "Trigger", m_actions.trigger },   { "Grip", m_actions.grip },
		{ "ButtonA", m_actions.buttonA },   { "ButtonB", m_actions.buttonB },
	};
	char unbound[160] = {};
	char perHand[160] = {};
	bool any = false;
	for ( const Named& a : all )
	{
		if ( a.handle == vr::k_ulInvalidActionHandle )
			continue;
		vr::InputBindingInfo_t info[8] = {};
		uint32_t n = 0;
		if ( m_input->GetActionBindingInfo( a.handle, info, sizeof( info[0] ), 8, &n ) !=
			 vr::VRInputError_None )
			continue;
		if ( n == 0 )
		{
			if ( unbound[0] )
				strncat_s( unbound, ", ", _TRUNCATE );
			strncat_s( unbound, a.name, _TRUNCATE );
			continue;
		}
		any = true;
		bool left = false, right = false;
		for ( uint32_t i = 0; i < n; ++i )
		{
			LogDebug( "bindings: %-10s dev='%s' input='%s' mode='%s' slot='%s'", a.name,
					  info[i].rchDevicePathName, info[i].rchInputPathName, info[i].rchModeName,
					  info[i].rchSlotName );
			if ( strstr( info[i].rchDevicePathName, "left" ) )
				left = true;
			if ( strstr( info[i].rchDevicePathName, "right" ) )
				right = true;
		}
		if ( !left || !right )
		{
			if ( perHand[0] )
				strncat_s( perHand, ", ", _TRUNCATE );
			strncat_s( perHand, a.name, _TRUNCATE );
		}
	}
	if ( !any && m_stickDiscoveryTries < 900 )
		return;   // not loaded yet
	m_stickClicksResolved = true;
	Log( "bindings: physical controls checked after %u frame(s) -- unbound: %s; on one hand "
		 "only: %s",
		 m_stickDiscoveryTries, unbound[0] ? unbound : "none", perHand[0] ? perHand : "none" );
	if ( unbound[0] || perHand[0] )
		LogWarn( "bindings: SteamVR loaded a binding without every control on both hands -- "
				 "if this game was rebound in SteamVR, reset it to the default" );
}

void OpenVRBackend::UpdateInput()
{
	m_inputState = VRInputState();

	if ( !m_input || m_actionSet == vr::k_ulInvalidActionSetHandle )
		return;

	vr::VRActiveActionSet_t active = {};
	active.ulActionSet = m_actionSet;
	active.ulRestrictedToDevice = vr::k_ulInvalidInputValueHandle;

	const vr::EVRInputError ie =
		m_input->UpdateActionState( &active, sizeof( active ), 1 );
	if ( ie != vr::VRInputError_None )
	{
		LogTrace( "openvr: UpdateActionState failed (%d)", (int)ie );
		return;
	}

	// Held: current state, whatever it is.
	const auto digitalHeld = [&]( vr::VRActionHandle_t h ) -> bool {
		if ( h == vr::k_ulInvalidActionHandle )
			return false;
		vr::InputDigitalActionData_t d = {};
		if ( m_input->GetDigitalActionData( h, &d, sizeof( d ),
											vr::k_ulInvalidInputValueHandle ) !=
			 vr::VRInputError_None )
			return false;
		return d.bActive && d.bState;
	};

	// Pressed: rising edge only. bChanged is relative to the previous
	// UpdateActionState, so this is exactly one true per physical press.
	const auto digitalPressed = [&]( vr::VRActionHandle_t h ) -> bool {
		if ( h == vr::k_ulInvalidActionHandle )
			return false;
		vr::InputDigitalActionData_t d = {};
		if ( m_input->GetDigitalActionData( h, &d, sizeof( d ),
											vr::k_ulInvalidInputValueHandle ) !=
			 vr::VRInputError_None )
			return false;
		return d.bActive && d.bState && d.bChanged;
	};

	// Pressed, but only when the press came from ONE hand.
	//
	// Falls back to either hand if the source handles never resolved, because a
	// control that answers the wrong hand is a nuisance and a control that
	// answers no hand is a dead feature -- and this project has already paid
	// once for latching a refusal instead of degrading.
	const auto digitalPressedOnHand = [&]( vr::VRActionHandle_t h, int hand ) -> bool {
		if ( h == vr::k_ulInvalidActionHandle )
			return false;
		const vr::VRInputValueHandle_t dev =
			( hand == kHandLeft || hand == kHandRight )
				? m_handSource[hand] : vr::k_ulInvalidInputValueHandle;
		vr::InputDigitalActionData_t d = {};
		if ( m_input->GetDigitalActionData( h, &d, sizeof( d ), dev ) !=
			 vr::VRInputError_None )
			return false;
		return d.bActive && d.bState && d.bChanged;
	};

	// Held, restricted to one hand. The `hold` grip mode needs the state, not
	// the edge, and the same fallback rule applies: an unresolved source handle
	// answers either hand rather than none.
	const auto digitalHeldOnHand = [&]( vr::VRActionHandle_t h, int hand ) -> bool {
		if ( h == vr::k_ulInvalidActionHandle )
			return false;
		const vr::VRInputValueHandle_t dev =
			( hand == kHandLeft || hand == kHandRight )
				? m_handSource[hand] : vr::k_ulInvalidInputValueHandle;
		vr::InputDigitalActionData_t d = {};
		if ( m_input->GetDigitalActionData( h, &d, sizeof( d ), dev ) !=
			 vr::VRInputError_None )
			return false;
		return d.bActive && d.bState;
	};

	const auto analog = [&]( vr::VRActionHandle_t h, float& x, float& y ) {
		x = 0.0f;
		y = 0.0f;
		if ( h == vr::k_ulInvalidActionHandle )
			return;
		vr::InputAnalogActionData_t a = {};
		if ( m_input->GetAnalogActionData( h, &a, sizeof( a ),
										   vr::k_ulInvalidInputValueHandle ) !=
			 vr::VRInputError_None )
			return;
		if ( !a.bActive )
			return;
		x = a.x;
		y = a.y;
	};

	const auto analogOnHand = [&]( vr::VRActionHandle_t h, int hand, float& x, float& y ) {
		x = 0.0f;
		y = 0.0f;
		if ( h == vr::k_ulInvalidActionHandle )
			return;
		const vr::VRInputValueHandle_t dev =
			( hand == kHandLeft || hand == kHandRight ) ? m_handSource[hand]
														: vr::k_ulInvalidInputValueHandle;
		vr::InputAnalogActionData_t a = {};
		if ( m_input->GetAnalogActionData( h, &a, sizeof( a ), dev ) != vr::VRInputError_None ||
			 !a.bActive )
			return;
		x = a.x;
		y = a.y;
	};

	// ---- roles ---------------------------------------------------------------
	//
	// The layout (2026-12-20), named for the player's roles rather than for a
	// physical hand -- so it mirrors for left-handed play by itself:
	//
	//   gun hand   trigger         fire;  grip + trigger: alt fire
	//              grip            holster draw in a zone; held alone: grenade
	//              upper (B / Y)   reload (drops the magazine)
	//   off hand   grip            magazine at the hip, the foregrip, else use
	//              grip twice      police radio (held from the second press)
	//              upper (B / Y)   weapon wheel, held
	//   both       lower (A / X)   jump
	//   move stick                 move; click recentres, double-click VR menu
	//   turn stick                 turn, down crouches, up zooms; click toggles
	//                              the flashlight, double-click pauses
	//
	// Which stick moves follows left_handed XOR swap_thumbsticks, as before. The
	// buttons follow the gun hand. GameInput turns these into game commands.
	DiscoverStickClicks();
	const int W = m_settings.leftHanded ? kHandLeft : kHandRight;
	const int O = ( W == kHandLeft ) ? kHandRight : kHandLeft;
	const int moveHand = ThumbsticksSwapped() ? kHandRight : kHandLeft;
	const int turnHand = ( moveHand == kHandLeft ) ? kHandRight : kHandLeft;
	VRInputState& s = m_inputState;

	analogOnHand( m_actions.stick, moveHand, s.moveX, s.moveY );
	analogOnHand( m_actions.stick, turnHand, s.turnX, s.turnY );

	s.weaponTrigger = digitalHeldOnHand( m_actions.trigger, W );
	s.offTrigger = digitalHeldOnHand( m_actions.trigger, O );
	s.weaponGrip = digitalHeldOnHand( m_actions.grip, W );
	s.weaponGripPressed = digitalPressedOnHand( m_actions.grip, W );
	s.offHandGrip = digitalHeldOnHand( m_actions.grip, O );
	s.offHandGripPressed = digitalPressedOnHand( m_actions.grip, O );

	// The raw trigger -- the menu pointer clicks with it. GameInput splits fire
	// and alt fire itself, because the grip changes what the trigger means.
	s.attack = s.weaponTrigger;
	s.attack2 = s.weaponTrigger && s.weaponGrip;
	// One jump button: under the thumb that is not walking, so it works on the run.
	s.jump = digitalHeldOnHand( m_actions.buttonA, turnHand );
	s.reload = digitalHeldOnHand( m_actions.buttonB, W );
	s.weaponMenu = digitalHeldOnHand( m_actions.buttonB, O );
	s.use = s.offHandGrip;
	s.nextWeapon = s.weaponGripPressed;   // a holster draw, when in a zone
	s.moveClickPressed = digitalPressedOnHand( m_actions.stickClick, moveHand );
	s.turnClickPressed = digitalPressedOnHand( m_actions.stickClick, turnHand );
	s.recenter = s.moveClickPressed;
	s.menu = s.turnClickPressed;          // GameInput wants a double click

	m_inputState.valid = true;
}

bool OpenVRBackend::Update()
{
	m_hmd.valid = false;
	if ( !m_system )
		return false;

	// Runtime events, headset standby and scene focus -- see PollSafetyState.
	PollSafetyState();

	// Input first, and unconditionally on the pose result: controllers keep
	// working while the headset pose is momentarily rejected, and a player who
	// cannot press Escape because tracking hiccuped is stuck.
	UpdateInput();

	vr::TrackedDevicePose_t poses[vr::k_unMaxTrackedDeviceCount];

	// ---- WHERE THE HEAD POSE COMES FROM, AND WHY IT CHANGED --------------
	//
	// It used to be GetDeviceToAbsoluteTrackingPose with an interval we worked
	// out ourselves:
	//
	//     frameDuration - secondsSinceVsync + vsyncToPhotons
	//
	// That is only stable if the call lands at the same point in every display
	// frame. This app does not: it free-runs at ~80 fps against a 90 Hz panel,
	// so `secondsSinceVsync` sweeps the whole frame period and the prediction
	// interval jitters with it -- by up to a full frame, every frame.
	//
	// Prediction error scales with VELOCITY, which is why the symptom was so
	// lopsided and so misleading. Walking at a few units per second, a jitter
	// of 11 ms moves the eye by hundredths of a unit: invisible. Turning the
	// head, the same jitter is a large and randomly-varying fraction of a
	// degree, every frame. Reported, correctly, as "walking is fine, turning
	// judders" -- which also rules out frame rate, because dropped frames would
	// hit both equally. That one sentence was worth more than three sessions of
	// heartbeat arithmetic.
	//
	// The compositor's renderPoses have none of this: they are predicted by the
	// runtime, for a specific frame, on its own cadence. We were already asking
	// for them every frame and dropping them on the floor.
	const bool useCompositor = m_useCompositorPoses && m_haveRenderPoses;
	if ( useCompositor )
	{
		memcpy( poses, m_renderPoses, sizeof( poses ) );
	}
	else
	{
		// Fallback, and the old behaviour. Still reachable before the first
		// WaitGetPoses -- and with submission off, when there is no compositor
		// frame loop to take poses from at all.
		m_system->GetDeviceToAbsoluteTrackingPose( vr::TrackingUniverseStanding,
												   PredictedSecondsToPhotons(),
												   poses, vr::k_unMaxTrackedDeviceCount );
	}

	// Measured either way. The spread on this is the whole argument for the
	// change, so it is reported even when it is no longer being used -- a
	// setting's effect and its justification are different claims.
	{
		const float pred = PredictedSecondsToPhotons();
		if ( pred < m_predMin ) m_predMin = pred;
		if ( pred > m_predMax ) m_predMax = pred;
		m_predSum += pred;
		++m_predCount;
	}

	// Hands come out of the same array the HMD does, so this is free. Resolved
	// by ROLE rather than by device index, because indices are assignment order
	// and a controller that sleeps and wakes can come back as a different one.
	for ( int hand = 0; hand < kHandCount; ++hand )
	{
		m_hands[hand] = ControllerPose();

		const vr::ETrackedControllerRole role = ( hand == kHandLeft )
			? vr::TrackedControllerRole_LeftHand
			: vr::TrackedControllerRole_RightHand;

		const vr::TrackedDeviceIndex_t idx =
			m_system->GetTrackedDeviceIndexForControllerRole( role );

		// ---- WHY IS A HAND NOT TRACKED? -----------------------------------
		//
		// "pointing hand not tracked" is what the menu pointer reports, and it
		// has three quite different causes that used to be indistinguishable:
		// no device assigned to the role at all (controller off, asleep, or
		// never paired), a pose the runtime marks invalid, and a pose it marks
		// valid but not Running_OK (out of range, or still calibrating).
		//
		// Reported ON CHANGE only, so a controller that sleeps and wakes says
		// so once each way rather than ninety times a second.
		int why = 0;                  // 0 tracked, 1 no role, 2 invalid, 3 result
		int result = -1;
		if ( idx == vr::k_unTrackedDeviceIndexInvalid ||
			 idx >= vr::k_unMaxTrackedDeviceCount )
		{
			why = 1;
		}
		else
		{
			result = (int)poses[idx].eTrackingResult;
			if ( !poses[idx].bPoseIsValid )
				why = 2;
			else if ( poses[idx].eTrackingResult != vr::TrackingResult_Running_OK )
				why = 3;
		}

		if ( why != m_handWhy[hand] )
		{
			m_handWhy[hand] = why;
			const char* name = ( hand == kHandLeft ) ? "left" : "right";
			switch ( why )
			{
			case 0:
				Log( "openvr: %s controller TRACKING (device %u)", name, idx );
				break;
			case 1:
				LogWarn( "openvr: %s controller has NO DEVICE assigned to its "
						 "role -- it is off, asleep, or not paired. Nothing that "
						 "needs a hand pose can work until it wakes.", name );
				break;
			case 2:
				LogWarn( "openvr: %s controller pose is INVALID (device %u, "
						 "result %d)", name, idx, result );
				break;
			default:
				LogWarn( "openvr: %s controller pose is valid but the runtime "
						 "reports result %d, not Running_OK (device %u) -- out "
						 "of range or still calibrating", name, result, idx );
				break;
			}
		}

		if ( why != 0 )
			continue;

		const vr::TrackedDevicePose_t& p = poses[idx];

		MatrixToSourcePose( p.mDeviceToAbsoluteTracking, m_settings.worldScale,
							m_hands[hand].angles, m_hands[hand].position );
		HmdVectorToSource( p.vVelocity, m_settings.worldScale, m_hands[hand].velocity );
		m_hands[hand].valid = true;
	}

	const vr::TrackedDevicePose_t& hmd = poses[vr::k_unTrackedDeviceIndex_Hmd];
	if ( !hmd.bPoseIsValid || hmd.eTrackingResult != vr::TrackingResult_Running_OK )
	{
		LogTrace( "openvr: pose rejected (valid=%d result=%d)",
				  hmd.bPoseIsValid ? 1 : 0, (int)hmd.eTrackingResult );
		return false;
	}

	MatrixToSourcePose( hmd.mDeviceToAbsoluteTracking, m_settings.worldScale,
						m_hmd.angles, m_hmd.position );
	m_hmd.valid = true;

	LogTrace( "openvr: ang=(%.2f %.2f %.2f) pos=(%.2f %.2f %.2f)",
			  m_hmd.angles.x, m_hmd.angles.y, m_hmd.angles.z,
			  m_hmd.position.x, m_hmd.position.y, m_hmd.position.z );
	return true;
}

//-----------------------------------------------------------------------------
// ---- SUBMISSION SAFETY: WHAT THE HEADSET AND COMPOSITOR ARE DOING ----------
//
// The crashing player said it happened "if I wait at the title screen". A Quest
// puts itself to sleep when it is taken off, and SteamVR's Oculus driver follows
// it into standby -- which makes the headset going idle a prime suspect for
// handing the runtime a frame it is no longer set up to take. Unproven: our own
// test headset (a Reverb G2 on WMR) slept and woke, and sat through a Windows
// lock, without a fault. So this is a catch to TEST, not a fix, and everything
// it does is reported:
//
//   * notable runtime EVENTS are kept as breadcrumbs and logged. This mod never
//     read the event queue before, so a headset going to sleep, the dashboard,
//     SteamVR quitting and the display dropping out all happened silently;
//   * the headset's activity and whether we hold scene focus, on change;
//   * with vr_pause_submit_on_standby = 1, frames stop going to the runtime
//     while the headset reports STANDBY, and resume the moment it wakes. The
//     frame loop (WaitGetPoses) keeps running, which is what holds focus.
//
// Scene focus is watched, never acted on: registering as a scene app is not
// enough to be given focus, and holding frames back until focus arrived could
// mean it never did.
//
// Standby only pauses on a TRANSITION into it. A driver that reported standby
// from the first frame would otherwise never be sent a single image, and that
// looks exactly like the mod not working.
//-----------------------------------------------------------------------------
const char* ActivityName( int level )
{
	switch ( level )
	{
		case vr::k_EDeviceActivityLevel_Idle:                    return "Idle";
		case vr::k_EDeviceActivityLevel_UserInteraction:         return "UserInteraction";
		case vr::k_EDeviceActivityLevel_UserInteraction_Timeout: return "UserInteraction_Timeout";
		case vr::k_EDeviceActivityLevel_Standby:                 return "STANDBY";
		case vr::k_EDeviceActivityLevel_Idle_Timeout:            return "Idle_Timeout";
		case -2:                                                 return "(not read yet)";
		default:                                                 return "Unknown";
	}
}

// Coarse classes, because the fine levels flap: any half second without head
// movement flips UserInteraction to UserInteraction_Timeout and back.
int ActivityClass( int level )
{
	switch ( level )
	{
		case vr::k_EDeviceActivityLevel_UserInteraction:
		case vr::k_EDeviceActivityLevel_UserInteraction_Timeout:
			return 0;
		case vr::k_EDeviceActivityLevel_Idle:
		case vr::k_EDeviceActivityLevel_Idle_Timeout:
			return 1;
		case vr::k_EDeviceActivityLevel_Standby:
			return 2;
		default:
			return 3;
	}
}

bool IsNotableEvent( uint32_t type )
{
	switch ( type )
	{
		case vr::VREvent_TrackedDeviceActivated:
		case vr::VREvent_TrackedDeviceDeactivated:
		case vr::VREvent_TrackedDeviceUserInteractionStarted:
		case vr::VREvent_TrackedDeviceUserInteractionEnded:
		case vr::VREvent_EnterStandbyMode:
		case vr::VREvent_LeaveStandbyMode:
		case vr::VREvent_SceneApplicationChanged:
		case vr::VREvent_DashboardActivated:
		case vr::VREvent_DashboardDeactivated:
		case vr::VREvent_Quit:
		case vr::VREvent_ProcessQuit:
		case vr::VREvent_DriverRequestedQuit:
		case vr::VREvent_Compositor_DisplayDisconnected:
		case vr::VREvent_Compositor_DisplayReconnected:
			return true;
		default:
			return false;
	}
}

void OpenVRBackend::PollSafetyState()
{
	// Events every frame: the queue is bounded and draining it is cheap. The
	// notable ones all go into the breadcrumbs, and into the log -- the first
	// 50, then every 50th, in case a driver repeats one endlessly.
	vr::VREvent_t ev;
	for ( int n = 0; n < 64 && m_system->PollNextEvent( &ev, sizeof( ev ) ); ++n )
	{
		if ( !IsNotableEvent( ev.eventType ) )
			continue;

		++m_notableEvents;
		const char* name = m_system->GetEventTypeNameFromEnum( (vr::EVREventType)ev.eventType );
		if ( !name )
			name = "?";
		if ( m_notableEvents <= 50 || ( m_notableEvents % 50 ) == 0 )
			Log( "openvr: event %s (device %u)", name, ev.trackedDeviceIndex );
		Breadcrumb( "openvr event %s (device %u)", name, ev.trackedDeviceIndex );
	}

	// The rest at 4 Hz. These are calls into the runtime, and nothing here
	// changes faster than a person takes a headset off.
	const DWORD now = GetTickCount();
	if ( m_lastSafetyPollMs && ( now - m_lastSafetyPollMs ) < 250 )
		return;
	m_lastSafetyPollMs = now;

	const int level =
		(int)m_system->GetTrackedDeviceActivityLevel( vr::k_unTrackedDeviceIndex_Hmd );
	const int cls = ActivityClass( level );
	if ( cls != m_activityClass )
	{
		if ( cls == 0 && ( m_activityClass == 1 || m_activityClass == 2 ) )
			++m_putOnCount;
		Log( "openvr: headset %s -> %s", ActivityName( m_activity ), ActivityName( level ) );
		Breadcrumb( "headset %s -> %s", ActivityName( m_activity ), ActivityName( level ) );
		m_activityClass = cls;
	}
	m_activity = level;
	if ( cls == 0 || cls == 1 )
		m_sawAwakeHmd = true;

	const bool wantPause = m_settings.pauseSubmitOnStandby && cls == 2 && m_sawAwakeHmd;
	if ( wantPause != m_standbyPaused )
	{
		m_standbyPaused = wantPause;
		if ( wantPause )
			Log( "openvr: headset in STANDBY -- frame submission PAUSED until it wakes "
				 "(vr_pause_submit_on_standby = 1). The frame loop keeps running." );
		else
			Log( "openvr: headset awake -- frame submission resumed" );
		Breadcrumb( wantPause ? "submission PAUSED: headset standby"
							  : "submission resumed: headset awake" );
	}

	if ( !m_compositor )
		return;

	const bool can = m_compositor->CanRenderScene();
	if ( !m_haveCanRender || can != m_canRender )
	{
		Log( "openvr: scene focus %s%s", can ? "OURS" : "NOT ours",
			 m_haveCanRender ? "" : " (first reading)" );
		Breadcrumb( "scene focus %s", can ? "ours" : "NOT ours" );
		m_canRender = can;
		m_haveCanRender = true;
	}

	// Frame statistics once a second, cached for the heartbeat so that thread
	// never calls into the runtime itself.
	if ( !m_lastStatsMs || ( now - m_lastStatsMs ) >= 1000 )
	{
		m_lastStatsMs = now;
		vr::Compositor_CumulativeStats stats = {};
		m_compositor->GetCumulativeStats( &stats, sizeof( stats ) );
		m_stats = stats;
		if ( !m_haveStats )
		{
			m_statsAtBeat = stats;
			m_haveStats = true;
		}
	}
}

//-----------------------------------------------------------------------------
// A fault inside a guarded runtime call. Three strikes: pause and retry twice,
// then stop submitting for the session. The game keeps running either way.
//-----------------------------------------------------------------------------
void OpenVRBackend::OnVRFault( const char* what )
{
	constexpr unsigned int kMaxFaults = 3;
	constexpr DWORD kPauseMs = 3000;

	++m_faults;

	char where[256];
	DescribeAddress( g_vrFault.address, where, sizeof( where ) );
	const char* op = ( g_vrFault.op == 0 )   ? "reading"
					 : ( g_vrFault.op == 1 ) ? "writing"
											 : "executing";

	_snprintf_s( m_lastFaultWhere, sizeof( m_lastFaultWhere ), _TRUNCATE, "%s, at %s",
				 what, where );
	m_lastFaultMs = GetTickCount() | 1;   // never 0, which means "no fault"

	if ( m_faults >= kMaxFaults )
	{
		m_faultDisabled = true;
		LogError( "openvr: FAULT #%u inside %s -- %s (0x%08lX) at %s, %s 0x%IX. Caught. "
				  "That is %u this session, so VR submission is now OFF until the game "
				  "restarts: it keeps running on the monitor and the headset holds its "
				  "last frame. Please send sinvr_crash.log, sinvr_crash.dmp and sinvr.log.",
				  m_faults, what, ExceptionName( g_vrFault.code ), g_vrFault.code, where,
				  op, g_vrFault.target, m_faults );
	}
	else
	{
		m_faultPauseUntilMs = GetTickCount() + kPauseMs;
		LogError( "openvr: FAULT #%u inside %s -- %s (0x%08lX) at %s, %s 0x%IX. Caught "
				  "instead of crashing (vr_submit_guard = 1): VR submission paused for "
				  "%lu s, then retried. The full report is in sinvr_crash.log.",
				  m_faults, what, ExceptionName( g_vrFault.code ), g_vrFault.code, where,
				  op, g_vrFault.target, (unsigned long)( kPauseMs / 1000 ) );
	}
	Breadcrumb( "FAULT #%u caught inside %s at %s", m_faults, what, where );
}

bool OpenVRBackend::SubmitPaused() const
{
	return m_standbyPaused || m_gpuMismatch || FaultPauseActive();
}

//-----------------------------------------------------------------------------
// ---- IS STEAMVR ON THE GAME'S GPU? -----------------------------------------
//
// The crashing machine was a laptop with an RTX 3070 AND an AMD GPU. DXVK
// picked the NVIDIA one, and every handle we pass comes from that device -- but
// nothing ever asked which GPU SteamVR drives the headset from. A frame handed
// across GPUs is a known way into a driver fault, so the runtime is asked once,
// on the first frame. Vulkan handles are per instance and we pass ours, so the
// two physical-device handles compare directly.
//-----------------------------------------------------------------------------
bool OpenVRBackend::CheckOutputDevice( const VulkanTextureDesc& tex )
{
	if ( m_gpuCheck != 0 )
		return !m_gpuMismatch;

	if ( !m_system || !tex.instance || !tex.physicalDevice )
	{
		m_gpuCheck = 3;
		LogWarn( "openvr: GPU check skipped -- no Vulkan instance or physical device in "
				 "the texture description" );
		return true;
	}

	uint64_t runtimeGpu = 0;
	m_system->GetOutputDevice( &runtimeGpu, vr::TextureType_Vulkan,
							   (VkInstance_T*)tex.instance );
	const uint64_t gameGpu = (uint64_t)(uintptr_t)tex.physicalDevice;

	if ( runtimeGpu == 0 )
	{
		m_gpuCheck = 3;
		LogWarn( "openvr: GPU check inconclusive -- SteamVR did not name the Vulkan GPU "
				 "it drives the headset from. Submitting as normal." );
		return true;
	}

	if ( runtimeGpu == gameGpu )
	{
		m_gpuCheck = 1;
		Log( "openvr: GPU check OK -- SteamVR drives the headset from the same Vulkan GPU "
			 "DXVK created the game's device on (%p)", tex.physicalDevice );
		return true;
	}

	m_gpuCheck = 2;
	m_gpuMismatch = m_settings.checkOutputDevice;
	LogError( "openvr: GPU MISMATCH -- SteamVR drives the headset from Vulkan GPU 0x%llX, "
			  "but DXVK created the game's device on %p. On a laptop with two graphics "
			  "chips, set SinEpisodes.exe to 'High performance' in Windows Settings > "
			  "System > Display > Graphics (and in the NVIDIA Control Panel) so both use "
			  "the same one. %s",
			  (unsigned long long)runtimeGpu, tex.physicalDevice,
			  m_gpuMismatch ? "Frames are NOT sent while this holds (vr_submit_check_gpu "
							  "= 1): the headset stays dark rather than risk the driver."
							: "Sending frames anyway (vr_submit_check_gpu = 0)." );
	Breadcrumb( "GPU MISMATCH: runtime 0x%llX, game %p",
				(unsigned long long)runtimeGpu, tex.physicalDevice );
	return !m_gpuMismatch;
}

//-----------------------------------------------------------------------------
// Heartbeat lines. Called from the heartbeat thread, and reads only what
// PollSafetyState cached. The two counters it resets can lose an increment to
// the render thread now and then -- fine for a diagnostic, and not worth a
// lock on the submit path.
//-----------------------------------------------------------------------------
void OpenVRBackend::LogSubmitSafety()
{
	if ( !m_compositor )
		return;

	const char* state = m_faultDisabled      ? "OFF after repeated faults"
						: m_gpuMismatch      ? "PAUSED: GPU mismatch"
						: m_standbyPaused    ? "paused: headset standby"
						: FaultPauseActive() ? "paused: recovering from a caught fault"
											 : "live";
	static const char* const gpu[] = { "not yet", "same GPU", "MISMATCH", "inconclusive" };

	Log( "vr safety: submission %s | headset %s | scene focus %s | %u fault(s) caught | "
		 "GPU check %s | %u runtime event(s) | since last: %u WaitGetPoses error(s) "
		 "(last %s), %u Submit error(s) (last %s)",
		 state, ActivityName( m_activity ),
		 !m_haveCanRender ? "?" : ( m_canRender ? "ours" : "NOT ours" ),
		 m_faults, gpu[( m_gpuCheck >= 0 && m_gpuCheck <= 3 ) ? m_gpuCheck : 0],
		 m_notableEvents, m_waitErrorsBeat, CompositorErrorName( m_lastWaitError ),
		 m_submitErrorsBeat, CompositorErrorName( m_lastSubmitError ) );
	m_waitErrorsBeat = 0;
	m_submitErrorsBeat = 0;

	if ( m_haveStats )
	{
		// Until the compositor attaches its counters to THIS process they are
		// the previous app's -- SteamVR Home's, usually -- and they restart when
		// ours begin. Differencing across that made the first line of the
		// 2026-09-13 test read 4294965109 presents. So: deltas only between two
		// readings that are both ours; a restart re-bases instead.
		const vr::Compositor_CumulativeStats now = m_stats;
		const bool ours = ( now.m_nPid == GetCurrentProcessId() );
		const bool continuous = ours && m_statsAtBeat.m_nPid == now.m_nPid &&
								now.m_nNumFramePresents >= m_statsAtBeat.m_nNumFramePresents;
		if ( continuous )
			Log( "vr safety: compositor since last -- %u presents, %u dropped, %u "
				 "reprojected, %u timed out | lifetime %u / %u / %u / %u",
				 now.m_nNumFramePresents - m_statsAtBeat.m_nNumFramePresents,
				 now.m_nNumDroppedFrames - m_statsAtBeat.m_nNumDroppedFrames,
				 now.m_nNumReprojectedFrames - m_statsAtBeat.m_nNumReprojectedFrames,
				 now.m_nNumTimedOut - m_statsAtBeat.m_nNumTimedOut,
				 now.m_nNumFramePresents, now.m_nNumDroppedFrames,
				 now.m_nNumReprojectedFrames, now.m_nNumTimedOut );
		else if ( ours )
			Log( "vr safety: compositor counters now belong to this process -- lifetime "
				 "%u presents, %u dropped, %u reprojected, %u timed out",
				 now.m_nNumFramePresents, now.m_nNumDroppedFrames,
				 now.m_nNumReprojectedFrames, now.m_nNumTimedOut );
		m_statsAtBeat = now;
	}
}

void OpenVRBackend::Shutdown()
{
	if ( m_system && m_ShutdownInternal )
	{
		m_ShutdownInternal();
		Log( "openvr: shut down" );
	}
	m_system = nullptr;

	if ( m_dll )
	{
		FreeLibrary( m_dll );
		m_dll = nullptr;
	}
}

} // namespace

IVRBackend* CreateOpenVRBackend()
{
	return new OpenVRBackend();
}

} // namespace sinvr
