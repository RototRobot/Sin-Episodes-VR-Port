// OpenXR backend.
//
// Adapted from Tomb Raider: Legend VR's xr_runtime.cpp (a 32-bit D3D9 game on
// the same DXVK interop), reshaped to this mod's IVRBackend.
//
// ---- ORDER, WHICH IS NOT OPTIONAL -------------------------------------------
//
//   1. DXVK creates its Vulkan instance (the game's Direct3DCreate9). Our fork
//      calls SinVRXrVulkanExtensions below first, which starts the runtime and
//      returns the Vulkan extensions it needs.
//   2. The mod's init thread sees OpenXR is up and creates this backend.
//   3. First Present: PrepareDevice creates the session on DXVK's device.
//   4. Every Present: SubmitSurfaces ends the frame, BeginFrame starts the next.
//
// ---- WHO MAY TOUCH THE QUEUE ------------------------------------------------
//
// DXVK submits to the same VkQueue from its own thread. The spec says exactly
// four calls use the queue: xrBeginFrame, xrEndFrame, xrAcquireSwapchainImage
// and xrReleaseSwapchainImage. Those run inside QueueLock. xrWaitFrame and
// everything that waits on DXVK (CopySurfaceToImage, ReleaseExternalImages) must
// NOT, or nothing can make progress: CPU near zero, frozen on the first frame.

#include <windows.h>
#include <d3d9.h>
#include <math.h>
#include <stdio.h>
#include <string>
#include <vector>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#define XR_USE_GRAPHICS_API_VULKAN
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include "vr_backend.h"
#include "../render/d3d9_vr_iface.h"
#include "../../common/openxr_boot.h"
#include "../../common/log.h"
#include "../../common/crash_handler.h"

namespace sinvr {
namespace {

constexpr float kRadToDeg = 57.2957795131f;

//-----------------------------------------------------------------------------
// Start-up, driven by DXVK through SinVRXrVulkanExtensions.
//-----------------------------------------------------------------------------
enum BootState
{
	kBootNotAsked = 0,   // DXVK has not called: an old d3d9.dll, or too early
	kBootNotWanted,
	kBootFailed,
	kBootReady,
};

SRWLOCK g_bootLock = SRWLOCK_INIT;
volatile LONG g_bootConfigured = 0;
volatile LONG g_bootState = kBootNotAsked;
std::string g_cfgRuntime = "openvr";
std::wstring g_cfgRuntimeJson;
bool g_cfgSubmitFrames = true;
xrboot::Instance g_xr;
std::string g_instanceExts;
std::string g_deviceExts;

PFN_xrGetVulkanGraphicsRequirementsKHR p_GetVulkanGraphicsRequirements = nullptr;
PFN_xrGetVulkanInstanceExtensionsKHR p_GetVulkanInstanceExtensions = nullptr;
PFN_xrGetVulkanDeviceExtensionsKHR p_GetVulkanDeviceExtensions = nullptr;
PFN_xrGetVulkanGraphicsDeviceKHR p_GetVulkanGraphicsDevice = nullptr;

// Names the runtime call in progress, so a crash report says which it was.
struct RuntimeCall
{
	explicit RuntimeCall( const char* what ) { ExternalCall() = what; }
	~RuntimeCall() { ExternalCall() = nullptr; }
};

// True on success. `reported` limits a per-frame call to one line.
bool Ok( XrResult r, const char* what, bool* reported = nullptr )
{
	if ( XR_SUCCEEDED( r ) )
		return true;
	if ( !reported || !*reported )
		LogError( "openxr: %s failed: %s", what, xrboot::ResultName( g_xr.instance, r ) );
	if ( reported )
		*reported = true;
	return false;
}

template <typename Fn>
bool LoadProc( const char* name, Fn* out )
{
	return XR_SUCCEEDED( xrGetInstanceProcAddr( g_xr.instance, name,
												(PFN_xrVoidFunction*)out ) ) && *out;
}

template <typename Fn>
bool ExtensionString( Fn fn, std::string& out )
{
	uint32_t size = 0;
	if ( XR_FAILED( fn( g_xr.instance, g_xr.system, 0, &size, nullptr ) ) )
		return false;
	std::vector<char> buffer( size + 1, 0 );
	if ( size && XR_FAILED( fn( g_xr.instance, g_xr.system, size, &size, buffer.data() ) ) )
		return false;
	out = buffer.data();
	return true;
}

bool BootRuntime()
{
	// The init thread reads the config; the game's thread can get here first.
	for ( int i = 0; i < 500 && !g_bootConfigured; ++i )
		Sleep( 20 );
	if ( !g_bootConfigured )
	{
		LogError( "openxr: sinvr.cfg was not read within 10 s -- using OpenVR" );
		return false;
	}

	if ( !xrboot::WantOpenXR( g_cfgRuntime.c_str(), g_cfgRuntimeJson.c_str(), &Log ) )
		return false;
	if ( !g_cfgSubmitFrames )
	{
		LogWarn( "openxr: submit_frames = 0 -- OpenXR only tracks while frames are being "
				 "submitted, so this run uses OpenVR" );
		return false;
	}

	wchar_t dir[MAX_PATH] = {};
	GetModuleFileNameW( nullptr, dir, MAX_PATH );
	if ( wchar_t* slash = wcsrchr( dir, L'\\' ) )
		*slash = 0;
	if ( !xrboot::LoadLoader( dir, &Log ) )
		return false;

	const DWORD t0 = GetTickCount();
	{
		RuntimeCall call( "OpenXR instance creation" );
		if ( !xrboot::Create( g_xr, g_cfgRuntimeJson.c_str(), &Log ) )
		{
			LogError( "openxr: %s", g_xr.error );
			return false;
		}
	}

	if ( !LoadProc( "xrGetVulkanGraphicsRequirementsKHR", &p_GetVulkanGraphicsRequirements ) ||
		 !LoadProc( "xrGetVulkanInstanceExtensionsKHR", &p_GetVulkanInstanceExtensions ) ||
		 !LoadProc( "xrGetVulkanDeviceExtensionsKHR", &p_GetVulkanDeviceExtensions ) ||
		 !LoadProc( "xrGetVulkanGraphicsDeviceKHR", &p_GetVulkanGraphicsDevice ) ||
		 !ExtensionString( p_GetVulkanInstanceExtensions, g_instanceExts ) ||
		 !ExtensionString( p_GetVulkanDeviceExtensions, g_deviceExts ) )
	{
		LogError( "openxr: the runtime would not name its Vulkan extensions" );
		xrboot::Destroy( g_xr );
		return false;
	}
	Log( "openxr: Vulkan instance extensions: %s", g_instanceExts.c_str() );
	Log( "openxr: Vulkan device extensions: %s", g_deviceExts.c_str() );
	Log( "openxr: runtime started in %lu ms", GetTickCount() - t0 );
	return true;
}

//-----------------------------------------------------------------------------
// Poses. OpenXR and OpenVR share a convention (right-handed, metres, +Y up, -Z
// forward), so a pose becomes the same 3x4 the OpenVR backend works from, and
// the two conversions below are that backend's, unchanged.
//-----------------------------------------------------------------------------
struct Mat34
{
	float m[3][4];
};

Mat34 FromPose( const XrPosef& p )
{
	const float x = p.orientation.x, y = p.orientation.y;
	const float z = p.orientation.z, w = p.orientation.w;
	Mat34 o;
	o.m[0][0] = 1.0f - 2.0f * ( y * y + z * z );
	o.m[0][1] = 2.0f * ( x * y - z * w );
	o.m[0][2] = 2.0f * ( x * z + y * w );
	o.m[1][0] = 2.0f * ( x * y + z * w );
	o.m[1][1] = 1.0f - 2.0f * ( x * x + z * z );
	o.m[1][2] = 2.0f * ( y * z - x * w );
	o.m[2][0] = 2.0f * ( x * z - y * w );
	o.m[2][1] = 2.0f * ( y * z + x * w );
	o.m[2][2] = 1.0f - 2.0f * ( x * x + y * y );
	o.m[0][3] = p.position.x;
	o.m[1][3] = p.position.y;
	o.m[2][3] = p.position.z;
	return o;
}

void ToSourcePose( const Mat34& m, float scale, QAngle& angles, Vector& position )
{
	float s = m.m[1][2];
	s = s < -1.0f ? -1.0f : ( s > 1.0f ? 1.0f : s );   // a rounded quaternion can overshoot
	angles.x = asinf( s ) * kRadToDeg;                          // pitch
	angles.y = atan2f( m.m[0][2], m.m[2][2] ) * kRadToDeg;      // yaw
	angles.z = atan2f( -m.m[1][0], m.m[1][1] ) * kRadToDeg;     // roll
	position.x = -m.m[2][3] * scale;
	position.y = -m.m[0][3] * scale;
	position.z = m.m[1][3] * scale;
}

//-----------------------------------------------------------------------------
// ---- THE TWO APIS PUT THE HAND IN DIFFERENT PLACES ---------------------------
//
// Every hand, holster and gun offset in this mod was tuned on OpenVR's raw
// device pose. OpenXR gives the grip pose, about 10 cm behind it and tilted.
// SteamVR's render models state where the OpenXR grip sits in the raw frame
// (component "openxr_grip"), so the conversion is raw = grip * Rel^-1 with
// Rel = a turn about X, then an offset in metres.
//-----------------------------------------------------------------------------
enum ControllerKind
{
	kCtrlNone = 0,
	kCtrlTouch,
	kCtrlWmr,      // HP Reverb G2 and the other WMR controllers: same numbers
	kCtrlIndex,
	kCtrlVive,
	kCtrlSimple,
};

bool GripRel( ControllerKind kind, int hand, float& degrees, float t[3] )
{
	t[0] = 0.0f;
	switch ( kind )
	{
	case kCtrlTouch:
		degrees = 20.6f;
		t[0] = ( hand == kHandLeft ) ? 0.007f : -0.007f;
		t[1] = -0.00182941f;
		t[2] = 0.1019482f;
		return true;
	case kCtrlWmr:
		degrees = 5.037f;
		t[1] = -0.00552809f;
		t[2] = 0.09688881f;
		return true;
	case kCtrlIndex:
		// No openxr_grip in the model; "handgrip" is the nearest thing to it.
		degrees = 9.7f;
		t[1] = -0.027f;
		t[2] = 0.14f;
		return true;
	default:
		degrees = 0.0f;
		t[1] = t[2] = 0.0f;
		return false;
	}
}

void GripToRaw( ControllerKind kind, int hand, Mat34& pose )
{
	float degrees, t[3];
	if ( !GripRel( kind, hand, degrees, t ) )
		return;
	const float c = cosf( degrees / kRadToDeg ), s = sinf( degrees / kRadToDeg );
	const float rel[3][3] = { { 1, 0, 0 }, { 0, c, -s }, { 0, s, c } };
	Mat34 o;
	for ( int i = 0; i < 3; ++i )
		for ( int j = 0; j < 3; ++j )
			o.m[i][j] = pose.m[i][0] * rel[j][0] + pose.m[i][1] * rel[j][1] +
						pose.m[i][2] * rel[j][2];
	for ( int i = 0; i < 3; ++i )
		o.m[i][3] = pose.m[i][3] -
					( o.m[i][0] * t[0] + o.m[i][1] * t[1] + o.m[i][2] * t[2] );
	pose = o;
}

const char* StateName( XrSessionState s )
{
	switch ( s )
	{
	case XR_SESSION_STATE_IDLE:         return "IDLE";
	case XR_SESSION_STATE_READY:        return "READY";
	case XR_SESSION_STATE_SYNCHRONIZED: return "SYNCHRONIZED";
	case XR_SESSION_STATE_VISIBLE:      return "VISIBLE";
	case XR_SESSION_STATE_FOCUSED:      return "FOCUSED";
	case XR_SESSION_STATE_STOPPING:     return "STOPPING";
	case XR_SESSION_STATE_LOSS_PENDING: return "LOSS_PENDING";
	case XR_SESSION_STATE_EXITING:      return "EXITING";
	default:                            return "UNKNOWN";
	}
}

struct QueueLock
{
	explicit QueueLock( IDirect3DVR9Mirror* d ) : dxvk( d ) { dxvk->LockSubmissionQueue(); }
	~QueueLock() { dxvk->UnlockSubmissionQueue(); }
	QueueLock( const QueueLock& ) = delete;
	QueueLock& operator=( const QueueLock& ) = delete;
	IDirect3DVR9Mirror* dxvk;
};

double NowMs()
{
	static LARGE_INTEGER freq = {};
	if ( !freq.QuadPart )
		QueryPerformanceFrequency( &freq );
	LARGE_INTEGER t;
	QueryPerformanceCounter( &t );
	return (double)t.QuadPart * 1000.0 / (double)freq.QuadPart;
}

//-----------------------------------------------------------------------------
class OpenXRBackend : public IVRBackend
{
public:
	bool Init( const VRBackendSettings& settings ) override;
	void Shutdown() override;
	bool Update() override;

	const HmdPose& Hmd() const override { return m_hmd; }
	const VRInputState& Input() const override { return m_input; }
	const ControllerPose& Controller( int hand ) const override
	{
		return m_hands[( hand == kHandRight ) ? kHandRight : kHandLeft];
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
	bool StickClicksSwapped() const override { return ThumbsticksSwapped(); }
	const char* StickClickName( int hand ) const override
	{
		const int moveHand = ThumbsticksSwapped() ? kHandRight : kHandLeft;
		return hand == moveHand ? "recentre (double: VR menu)"
								: "flashlight (double: pause)";
	}
	bool IsReady() const override { return m_ready; }
	const char* Name() const override { return "OpenXR"; }
	const char* LastError() const override { return m_error; }

	bool CanSubmit() const override { return m_ready; }
	bool WantsSurfaces() const override { return true; }
	void PrepareDevice( IDirect3DVR9Mirror* dxvk, IDirect3DDevice9* device ) override;
	bool SubmitSurfaces( IDirect3DSurface9* const surfaces[2],
						 const EyeBounds bounds[2] ) override;
	bool BeginFrame() override;

	// The Present hook primes the frame loop with an extra BeginFrame when
	// this is false. OpenXR must not have that: a frame begun has to be the
	// one the game then draws, and submitting with none open is harmless.
	bool HavePoses() const override { return true; }

	// The OpenVR texture hand-over; the hook takes the surface path instead.
	void PreSubmit() override {}
	void PostSubmit() override {}
	bool SubmitBothEyes( const VulkanTextureDesc& ) override { return false; }
	bool SubmitEye( int, const VulkanTextureDesc&, const EyeBounds& ) override { return false; }

	void RecommendedRenderTargetSize( unsigned int& w, unsigned int& h ) const override
	{
		w = g_xr.width;
		h = g_xr.height;
	}
	const EyeParams& GetEyeParams( int eye ) const override
	{
		return m_eyes[( eye == kEyeRight ) ? kEyeRight : kEyeLeft];
	}
	unsigned int HeadsetPutOnCount() const override { return m_putOnCount; }
	void LogSubmitSafety() override;
	bool Vibrate( int hand, float seconds, float frequency, float amplitude ) override;
	bool HapticsBound() const override { return m_attached && m_actHaptic != XR_NULL_HANDLE; }
	bool FingerCurl( int hand, float curl[5] ) const override;

private:
	struct Located
	{
		bool valid = false;
		Mat34 pose = {};
		XrVector3f velocity = {};
	};

	bool CreateSession();
	void DestroySession();
	void PollEvents();
	void SetState( XrSessionState s );
	bool EnsureSwapchain( unsigned int w, unsigned int h );
	void DestroySwapchain();
	bool EndFrame( const XrRect2Di* rects, bool releaseImage );
	void Locate( XrSpace space, XrTime time, Located& out );
	void LocateViews( XrTime time );
	void SetEye( int eye, const XrView& view );

	XrPath Path( const char* text );
	XrAction MakeAction( const char* name, const char* label, XrActionType type );
	bool CreateActions();
	void AttachActions();
	void ReadProfiles();
	void UpdateInput();
	bool Button( XrAction action, int hand );
	float Analog( XrAction action, int hand );
	void Stick( int hand, float& x, float& y );

	VRBackendSettings m_settings;
	bool m_ready = false;
	char m_error[256] = "not initialised";

	IDirect3DVR9Mirror* m_dxvk = nullptr;
	bool m_sessionTried = false;
	XrSession m_session = XR_NULL_HANDLE;
	XrSessionState m_state = XR_SESSION_STATE_UNKNOWN;
	bool m_running = false;
	bool m_seenVisible = false;
	XrSpace m_space = XR_NULL_HANDLE;     // play space, floor-level
	XrSpace m_viewSpace = XR_NULL_HANDLE; // the head

	// The frame in progress. m_views are what the game draws it with, and so
	// what xrEndFrame has to be told.
	bool m_begun = false;
	XrFrameState m_frame = { XR_TYPE_FRAME_STATE };
	XrView m_views[2] = { { XR_TYPE_VIEW }, { XR_TYPE_VIEW } };
	bool m_viewsValid = false;
	Located m_headNext;
	Located m_handNext[kHandCount];

	XrSwapchain m_swapchain = XR_NULL_HANDLE;
	unsigned int m_scW = 0, m_scH = 0;
	bool m_scFailed = false;
	int64_t m_scFormat = 0;
	std::vector<XrSwapchainImageVulkanKHR> m_scImages;
	uint32_t m_scIndex = 0;
	bool m_scAcquired = false;

	XrActionSet m_actionSet = XR_NULL_HANDLE;
	XrPath m_handPath[2] = { XR_NULL_PATH, XR_NULL_PATH };
	XrAction m_actStick = XR_NULL_HANDLE;
	XrAction m_actStickClick = XR_NULL_HANDLE;
	XrAction m_actTrigger = XR_NULL_HANDLE;
	XrAction m_actGrip = XR_NULL_HANDLE;
	XrAction m_actA = XR_NULL_HANDLE;     // lower: A / X
	XrAction m_actB = XR_NULL_HANDLE;     // upper: B / Y
	XrAction m_actPose = XR_NULL_HANDLE;
	XrAction m_actHaptic = XR_NULL_HANDLE;
	XrSpace m_handSpace[2] = { XR_NULL_HANDLE, XR_NULL_HANDLE };
	bool m_attached = false;
	bool m_inputActive = false;
	bool m_profileDirty = true;
	ControllerKind m_kind[2] = { kCtrlNone, kCtrlNone };
	char m_profile[2][XR_MAX_PATH_LENGTH] = { "", "" };

	// Physical state per hand, for the edges and the finger curl.
	struct Physical
	{
		float trigger = 0.0f, grip = 0.0f;
		bool triggerHeld = false, gripHeld = false, a = false, b = false, click = false;
	};
	Physical m_phys[2];

	HmdPose m_hmd;
	ControllerPose m_hands[kHandCount];
	int m_handWhy[kHandCount] = { -1, -1 };
	VRInputState m_input;
	EyeParams m_eyes[kEyeCount];
	bool m_eyesReal = false;
	unsigned int m_putOnCount = 0;

	// Heartbeat numbers. Written by the render thread, read by the heartbeat.
	unsigned int m_nFrames = 0, m_nLayers = 0, m_nHidden = 0, m_nFailed = 0, m_nLate = 0;
	double m_waitSum = 0.0, m_waitMax = 0.0, m_submitSum = 0.0;
	XrTime m_lastDisplayTime = 0;
};

bool OpenXRBackend::Init( const VRBackendSettings& settings )
{
	m_settings = settings;
	if ( g_xr.instance == XR_NULL_HANDLE )
	{
		strcpy_s( m_error, "no OpenXR instance" );
		return false;
	}

	// The runtime only says where the eyes are once a session is running. Until
	// then: a plausible headset, so nothing downstream sees an empty frustum.
	for ( int eye = 0; eye < kEyeCount; ++eye )
	{
		EyeParams& p = m_eyes[eye];
		p = EyeParams();
		p.offsetRight = ( eye == kEyeRight ? 0.032f : -0.032f ) * settings.worldScale;
		p.valid = true;
	}

	m_ready = true;
	strcpy_s( m_error, "none" );
	Log( "openxr: backend ready, world scale %.2f units per metre. The session starts at the "
		 "first frame. vr_submit_guard, vr_submit_check_gpu and vr_pause_submit_on_standby are "
		 "OpenVR settings and do nothing here; the runtime itself says when not to draw.",
		 settings.worldScale );
	return true;
}

void OpenXRBackend::PrepareDevice( IDirect3DVR9Mirror* dxvk, IDirect3DDevice9* device )
{
	if ( m_sessionTried || !m_ready || !dxvk || !device )
		return;
	m_sessionTried = true;
	m_dxvk = dxvk;

	using VersionFn = UINT( __stdcall* )();
	HMODULE d3d9 = GetModuleHandleA( "d3d9.dll" );
	VersionFn version = d3d9 ? (VersionFn)GetProcAddress( d3d9, "SinVROpenXRVersion" ) : nullptr;
	if ( !version || version() < kOpenXRAbiVersion )
	{
		LogError( "openxr: this d3d9.dll is older than this sinvr.dll -- copy both. No VR." );
		return;
	}

	if ( CreateSession() )
	{
		// The session lives on DXVK's VkDevice and has to go before it does. The
		// game destroys its device while quitting, where nothing of ours runs,
		// so hold a reference: the device then outlives the session and both go
		// with the process.
		device->AddRef();
	}
	else
	{
		LogError( "openxr: no session, so nothing will reach the headset this run. Set "
				  "vr_runtime = openvr in sinvr.cfg to go through SteamVR instead." );
		DestroySession();
	}
}

bool OpenXRBackend::CreateSession()
{
	D3D9VRDeviceDesc vk = {};
	if ( FAILED( m_dxvk->GetDeviceDesc( &vk ) ) )
	{
		LogError( "openxr: DXVK would not describe its device" );
		return false;
	}

	// Mandatory before xrCreateSession, whatever it answers.
	XrGraphicsRequirementsVulkanKHR req = { XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR };
	if ( !Ok( p_GetVulkanGraphicsRequirements( g_xr.instance, g_xr.system, &req ),
			  "xrGetVulkanGraphicsRequirementsKHR" ) )
		return false;

	VkPhysicalDevice wanted = VK_NULL_HANDLE;
	if ( Ok( p_GetVulkanGraphicsDevice( g_xr.instance, g_xr.system, (VkInstance)vk.Instance,
										&wanted ),
			 "xrGetVulkanGraphicsDeviceKHR" ) )
	{
		if ( wanted == (VkPhysicalDevice)vk.PhysicalDevice )
			Log( "openxr: GPU check OK -- the headset is on the GPU DXVK renders with" );
		else
			LogError( "openxr: GPU MISMATCH -- the headset is on a different GPU from the one "
					  "the game runs on; the session will probably be refused. On a laptop, "
					  "set SinEpisodes_laa.exe to 'High performance' in Windows graphics "
					  "settings." );
	}

	XrGraphicsBindingVulkanKHR binding = { XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR };
	binding.instance = (VkInstance)vk.Instance;
	binding.physicalDevice = (VkPhysicalDevice)vk.PhysicalDevice;
	binding.device = (VkDevice)vk.Device;
	binding.queueFamilyIndex = vk.QueueFamilyIndex;
	binding.queueIndex = vk.QueueIndex;

	XrSessionCreateInfo info = { XR_TYPE_SESSION_CREATE_INFO };
	info.next = &binding;
	info.systemId = g_xr.system;
	XrResult r;
	{
		QueueLock lock( m_dxvk );
		RuntimeCall call( "xrCreateSession" );
		r = xrCreateSession( g_xr.instance, &info, &m_session );
	}
	if ( !Ok( r, "xrCreateSession" ) )
	{
		m_session = XR_NULL_HANDLE;
		return false;
	}

	// ---- THE FLOOR ----------------------------------------------------------
	//
	// The mod measures from the floor (OpenVR's standing space): the physical
	// crouch compares the head's height with the standing one. STAGE is the same
	// thing. LOCAL starts at the head, so it is moved down to a likely floor.
	uint32_t count = 0;
	xrEnumerateReferenceSpaces( m_session, 0, &count, nullptr );
	std::vector<XrReferenceSpaceType> types( count );
	if ( count )
		xrEnumerateReferenceSpaces( m_session, count, &count, types.data() );
	bool stage = false;
	for ( XrReferenceSpaceType t : types )
		stage = stage || t == XR_REFERENCE_SPACE_TYPE_STAGE;

	XrReferenceSpaceCreateInfo space = { XR_TYPE_REFERENCE_SPACE_CREATE_INFO };
	space.poseInReferenceSpace.orientation.w = 1.0f;
	if ( stage )
	{
		space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE;
		stage = Ok( xrCreateReferenceSpace( m_session, &space, &m_space ),
					"xrCreateReferenceSpace (STAGE)" );
	}
	if ( !stage )
	{
		space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
		space.poseInReferenceSpace.position.y = -1.6f;
		if ( !Ok( xrCreateReferenceSpace( m_session, &space, &m_space ),
				  "xrCreateReferenceSpace (LOCAL)" ) )
			return false;
		space.poseInReferenceSpace.position.y = 0.0f;
	}
	Log( "openxr: play space is %s", stage ? "STAGE (floor level)"
										   : "LOCAL, with the floor assumed 1.6 m below the head" );
	space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
	if ( !Ok( xrCreateReferenceSpace( m_session, &space, &m_viewSpace ),
			  "xrCreateReferenceSpace (VIEW)" ) )
		return false;

	if ( m_settings.controllerInput )
		AttachActions();
	else
		Log( "openxr: controller input disabled by config" );

	Log( "openxr: session created (Vulkan queue family %u, index %u)", vk.QueueFamilyIndex,
		 vk.QueueIndex );
	return true;
}

void OpenXRBackend::DestroySession()
{
	DestroySwapchain();
	if ( m_session != XR_NULL_HANDLE )
	{
		QueueLock lock( m_dxvk );
		RuntimeCall call( "xrDestroySession" );
		xrDestroySession( m_session );   // takes its spaces with it
		Log( "openxr: session destroyed" );
	}
	m_session = XR_NULL_HANDLE;
	m_space = m_viewSpace = XR_NULL_HANDLE;
	m_handSpace[0] = m_handSpace[1] = XR_NULL_HANDLE;
	m_attached = m_inputActive = false;
	m_running = m_begun = false;
	m_headNext = Located();
	m_handNext[0] = m_handNext[1] = Located();
}

void OpenXRBackend::Shutdown()
{
	DestroySession();
	xrboot::Destroy( g_xr );
	m_ready = false;
}

//-----------------------------------------------------------------------------
// Session state
//-----------------------------------------------------------------------------
void OpenXRBackend::SetState( XrSessionState s )
{
	Log( "openxr: session %s -> %s", StateName( m_state ), StateName( s ) );
	Breadcrumb( "openxr session %s -> %s", StateName( m_state ), StateName( s ) );

	// Shown again after being hidden: the headset went back on. Not from
	// FOCUSED -> VISIBLE -> FOCUSED, which is only the runtime's menu.
	if ( s == XR_SESSION_STATE_VISIBLE && m_state == XR_SESSION_STATE_SYNCHRONIZED )
	{
		if ( m_seenVisible )
			++m_putOnCount;
		m_seenVisible = true;
	}
	m_state = s;

	switch ( s )
	{
	case XR_SESSION_STATE_READY:
	{
		XrSessionBeginInfo begin = { XR_TYPE_SESSION_BEGIN_INFO };
		begin.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
		RuntimeCall call( "xrBeginSession" );
		m_running = Ok( xrBeginSession( m_session, &begin ), "xrBeginSession" );
		break;
	}
	case XR_SESSION_STATE_STOPPING:
	{
		RuntimeCall call( "xrEndSession" );
		m_running = false;
		Ok( xrEndSession( m_session ), "xrEndSession" );
		break;
	}
	case XR_SESSION_STATE_EXITING:
	case XR_SESSION_STATE_LOSS_PENDING:
		// The player quit from the runtime, or the headset went away. The game
		// carries on flat; nothing restarts the session.
		m_running = false;
		LogWarn( "openxr: the runtime ended the session -- the game continues on the monitor "
				 "only until it is restarted" );
		break;
	default:
		break;
	}
	if ( !m_running )
	{
		m_headNext.valid = false;
		m_handNext[0].valid = m_handNext[1].valid = false;
	}
}

void OpenXRBackend::PollEvents()
{
	XrEventDataBuffer event = { XR_TYPE_EVENT_DATA_BUFFER };
	while ( xrPollEvent( g_xr.instance, &event ) == XR_SUCCESS )
	{
		switch ( event.type )
		{
		case XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED:
		{
			const auto* e = (const XrEventDataSessionStateChanged*)&event;
			if ( e->session == m_session )
				SetState( e->state );
			break;
		}
		case XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED:
			m_profileDirty = true;
			break;
		case XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING:
			Log( "openxr: the play space was recentred or changed" );
			break;
		case XR_TYPE_EVENT_DATA_EVENTS_LOST:
			LogWarn( "openxr: the runtime dropped some events" );
			break;
		case XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING:
			LogWarn( "openxr: the runtime is shutting down" );
			m_running = false;
			m_headNext.valid = false;
			break;
		default:
			break;
		}
		event = { XR_TYPE_EVENT_DATA_BUFFER };
	}
}

//-----------------------------------------------------------------------------
// The frame
//-----------------------------------------------------------------------------
bool OpenXRBackend::BeginFrame()
{
	if ( m_session == XR_NULL_HANDLE )
		return false;

	// Begun but never submitted (a skipped submit): it still has to be ended,
	// or the session stalls.
	if ( m_begun )
		EndFrame( nullptr, false );

	PollEvents();
	if ( !m_running )
		return false;

	static bool waitReported = false, beginReported = false;
	const double t0 = NowMs();
	m_frame = { XR_TYPE_FRAME_STATE };
	XrResult r;
	{
		RuntimeCall call( "xrWaitFrame" );
		r = xrWaitFrame( m_session, nullptr, &m_frame );
	}
	if ( !Ok( r, "xrWaitFrame", &waitReported ) )
		return false;
	const double waited = NowMs() - t0;
	m_waitSum += waited;
	if ( waited > m_waitMax )
		m_waitMax = waited;
	{
		QueueLock lock( m_dxvk );
		RuntimeCall call( "xrBeginFrame" );
		r = xrBeginFrame( m_session, nullptr );
	}
	if ( !Ok( r, "xrBeginFrame", &beginReported ) )
		return false;
	m_begun = true;

	// More than one and a half display periods since the last frame's slot: at
	// least one refresh had no new image from us.
	++m_nFrames;
	if ( m_lastDisplayTime && m_frame.predictedDisplayPeriod > 0 &&
		 m_frame.predictedDisplayTime - m_lastDisplayTime >
			 m_frame.predictedDisplayPeriod * 3 / 2 )
		++m_nLate;
	m_lastDisplayTime = m_frame.predictedDisplayTime;

	const XrTime time = m_frame.predictedDisplayTime;
	Locate( m_viewSpace, time, m_headNext );
	for ( int hand = 0; hand < kHandCount; ++hand )
	{
		Locate( m_handSpace[hand], time, m_handNext[hand] );
		if ( m_handNext[hand].valid )
			GripToRaw( m_kind[hand], hand, m_handNext[hand].pose );
	}
	LocateViews( time );
	return true;
}

void OpenXRBackend::Locate( XrSpace space, XrTime time, Located& out )
{
	out = Located();
	if ( space == XR_NULL_HANDLE )
		return;
	XrSpaceVelocity velocity = { XR_TYPE_SPACE_VELOCITY };
	XrSpaceLocation location = { XR_TYPE_SPACE_LOCATION };
	location.next = &velocity;
	if ( XR_FAILED( xrLocateSpace( space, m_space, time, &location ) ) )
		return;
	const XrSpaceLocationFlags need =
		XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
	if ( ( location.locationFlags & need ) != need )
		return;
	out.valid = true;
	out.pose = FromPose( location.pose );
	if ( velocity.velocityFlags & XR_SPACE_VELOCITY_LINEAR_VALID_BIT )
		out.velocity = velocity.linearVelocity;
}

void OpenXRBackend::LocateViews( XrTime time )
{
	const XrViewStateFlags need =
		XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
	XrViewLocateInfo where = { XR_TYPE_VIEW_LOCATE_INFO };
	where.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
	where.displayTime = time;

	// In the play space, for the layer.
	uint32_t count = 0;
	XrViewState state = { XR_TYPE_VIEW_STATE };
	where.space = m_space;
	m_views[0] = m_views[1] = { XR_TYPE_VIEW };
	m_viewsValid = XR_SUCCEEDED( xrLocateViews( m_session, &where, &state, 2, &count, m_views ) ) &&
				   count == 2 && ( state.viewStateFlags & need ) == need;

	// Relative to the head, for the renderer. Every frame: the IPD can change.
	XrView eyes[2] = { { XR_TYPE_VIEW }, { XR_TYPE_VIEW } };
	state = { XR_TYPE_VIEW_STATE };
	where.space = m_viewSpace;
	if ( XR_SUCCEEDED( xrLocateViews( m_session, &where, &state, 2, &count, eyes ) ) &&
		 count == 2 && ( state.viewStateFlags & need ) == need )
	{
		SetEye( kEyeLeft, eyes[0] );
		SetEye( kEyeRight, eyes[1] );
		m_eyesReal = true;
	}
}

void OpenXRBackend::SetEye( int eye, const XrView& view )
{
	EyeParams p;
	p.tanLeft = tanf( view.fov.angleLeft );
	p.tanRight = tanf( view.fov.angleRight );
	// OpenVR's GetProjectionRaw calls the DOWN edge "top", and EyeParams (and
	// the projection built from it) follow OpenVR. Invisible when mixed up on a
	// G2, whose view is nearly symmetric; degrees of pitch error on a Quest.
	p.tanTop = tanf( view.fov.angleDown );
	p.tanBottom = tanf( view.fov.angleUp );
	if ( !isfinite( p.tanLeft ) || !isfinite( p.tanRight ) || !isfinite( p.tanTop ) ||
		 !isfinite( p.tanBottom ) || p.tanRight <= p.tanLeft || p.tanBottom <= p.tanTop )
	{
		m_viewsValid = false;
		return;
	}

	const Mat34 m = FromPose( view.pose );
	p.offsetRight = m.m[0][3] * m_settings.worldScale;
	p.offsetUp = m.m[1][3] * m_settings.worldScale;
	p.offsetBack = m.m[2][3] * m_settings.worldScale;
	QAngle a = { 0.0f, 0.0f, 0.0f };
	Vector ignored = { 0.0f, 0.0f, 0.0f };
	ToSourcePose( m, 1.0f, a, ignored );
	p.pitchOffset = a.x;
	p.yawOffset = a.y;
	p.rollOffset = a.z;
	p.canted = fabsf( a.x ) > 0.1f || fabsf( a.y ) > 0.1f || fabsf( a.z ) > 0.1f;
	p.valid = true;

	const EyeParams& old = m_eyes[eye];
	const bool changed = !m_eyesReal || fabsf( p.tanLeft - old.tanLeft ) > 0.002f ||
						 fabsf( p.tanRight - old.tanRight ) > 0.002f ||
						 fabsf( p.tanTop - old.tanTop ) > 0.002f ||
						 fabsf( p.tanBottom - old.tanBottom ) > 0.002f ||
						 fabsf( p.offsetRight - old.offsetRight ) > 0.02f;
	static unsigned int s_logged = 0;
	if ( changed && s_logged < 20 )
	{
		++s_logged;
		Log( "openxr: eye %d tan(l=%.4f r=%.4f t=%.4f b=%.4f) offset(right=%.2f up=%.2f "
			 "back=%.2f units) turn(pitch=%.2f yaw=%.2f roll=%.2f deg)%s",
			 eye, p.tanLeft, p.tanRight, p.tanTop, p.tanBottom, p.offsetRight, p.offsetUp,
			 p.offsetBack, p.pitchOffset, p.yawOffset, p.rollOffset,
			 ( fabsf( a.x ) > 1.0f || fabsf( a.y ) > 1.0f || fabsf( a.z ) > 1.0f )
				 ? " -- CANTED display: suspect this first if the eyes do not fuse"
				 : "" );
	}
	m_eyes[eye] = p;
}

bool OpenXRBackend::EnsureSwapchain( unsigned int w, unsigned int h )
{
	if ( m_swapchain != XR_NULL_HANDLE && m_scW == w && m_scH == h )
		return true;
	if ( m_scFailed && m_scW == w && m_scH == h )
		return false;    // refused once at this size; do not ask every frame
	DestroySwapchain();
	m_scW = w;
	m_scH = h;
	m_scFailed = true;

	uint32_t count = 0;
	if ( !Ok( xrEnumerateSwapchainFormats( m_session, 0, &count, nullptr ),
			  "xrEnumerateSwapchainFormats" ) )
		return false;
	std::vector<int64_t> formats( count );
	if ( count )
		xrEnumerateSwapchainFormats( m_session, count, &count, formats.data() );

	// The eye images are BGRA8 holding gamma-encoded colour. An sRGB swapchain
	// of the same layout takes the bits unchanged and tells the runtime how to
	// read them; UNORM would come out too dark, RGBA needs a converting blit.
	const int64_t wanted[] = { VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_SRGB,
							   VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM };
	m_scFormat = 0;
	for ( int64_t want : wanted )
	{
		for ( int64_t have : formats )
			if ( have == want )
				m_scFormat = want;
		if ( m_scFormat )
			break;
	}
	if ( !m_scFormat )
	{
		LogError( "openxr: the runtime offers no 8-bit colour swapchain format" );
		return false;
	}
	if ( m_scFormat == VK_FORMAT_B8G8R8A8_UNORM || m_scFormat == VK_FORMAT_R8G8B8A8_UNORM )
		LogWarn( "openxr: no sRGB swapchain format -- the picture will look too dark" );

	XrSwapchainCreateInfo info = { XR_TYPE_SWAPCHAIN_CREATE_INFO };
	info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT |
					  XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
	info.format = m_scFormat;
	info.sampleCount = 1;
	info.width = w;
	info.height = h;
	info.faceCount = 1;
	info.arraySize = 1;
	info.mipCount = 1;
	XrResult r;
	{
		QueueLock lock( m_dxvk );
		RuntimeCall call( "xrCreateSwapchain" );
		r = xrCreateSwapchain( m_session, &info, &m_swapchain );
	}
	if ( !Ok( r, "xrCreateSwapchain" ) )
	{
		m_swapchain = XR_NULL_HANDLE;
		return false;
	}

	count = 0;
	xrEnumerateSwapchainImages( m_swapchain, 0, &count, nullptr );
	m_scImages.assign( count, { XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR } );
	if ( !count || !Ok( xrEnumerateSwapchainImages( m_swapchain, count, &count,
							(XrSwapchainImageBaseHeader*)m_scImages.data() ),
						"xrEnumerateSwapchainImages" ) )
	{
		DestroySwapchain();
		m_scW = w;
		m_scH = h;
		m_scFailed = true;
		return false;
	}
	m_scFailed = false;
	Log( "openxr: swapchain %ux%u (both eyes side by side), VkFormat %d, %u images", w, h,
		 (int)m_scFormat, count );
	Log( "openxr: modules on the VR path:" );
	DescribeVRModules( Log );
	return true;
}

void OpenXRBackend::DestroySwapchain()
{
	if ( m_swapchain != XR_NULL_HANDLE )
	{
		m_dxvk->ReleaseExternalImages();   // waits for the GPU; queue not locked
		QueueLock lock( m_dxvk );
		RuntimeCall call( "xrDestroySwapchain" );
		xrDestroySwapchain( m_swapchain );
	}
	m_swapchain = XR_NULL_HANDLE;
	m_scImages.clear();
	m_scAcquired = false;
	m_scFailed = false;
	m_scW = m_scH = 0;
}

// Ends the open frame: with the two eyes when `rects` is given, else empty.
// The queue lock flushes DXVK first, so a copy recorded just before this is on
// the queue by the time the image is released -- the order the spec asks for,
// without waiting for the GPU to finish.
bool OpenXRBackend::EndFrame( const XrRect2Di* rects, bool releaseImage )
{
	static bool endReported = false, releaseReported = false;
	m_begun = false;

	XrCompositionLayerProjectionView views[2];
	XrCompositionLayerProjection layer = { XR_TYPE_COMPOSITION_LAYER_PROJECTION };
	const XrCompositionLayerBaseHeader* layers[1] = {
		(const XrCompositionLayerBaseHeader*)&layer };
	XrFrameEndInfo end = { XR_TYPE_FRAME_END_INFO };
	end.displayTime = m_frame.predictedDisplayTime;
	end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;

	QueueLock lock( m_dxvk );
	if ( releaseImage )
	{
		RuntimeCall call( "xrReleaseSwapchainImage" );
		if ( !Ok( xrReleaseSwapchainImage( m_swapchain, nullptr ), "xrReleaseSwapchainImage",
				  &releaseReported ) )
			rects = nullptr;
		m_scAcquired = false;
	}
	if ( rects )
	{
		for ( int i = 0; i < 2; ++i )
		{
			views[i] = { XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW };
			views[i].pose = m_views[i].pose;
			views[i].fov = m_views[i].fov;
			views[i].subImage.swapchain = m_swapchain;
			views[i].subImage.imageRect = rects[i];
		}
		layer.space = m_space;
		layer.viewCount = 2;
		layer.views = views;
		end.layerCount = 1;
		end.layers = layers;
	}
	RuntimeCall call( "xrEndFrame" );
	return Ok( xrEndFrame( m_session, &end ), "xrEndFrame", &endReported ) && rects;
}

bool OpenXRBackend::SubmitSurfaces( IDirect3DSurface9* const surfaces[2],
									const EyeBounds bounds[2] )
{
	if ( !m_begun )
		return true;    // no session running yet, or the headset is off: not a failure

	const double t0 = NowMs();
	if ( !m_frame.shouldRender || !m_viewsValid )
	{
		++m_nHidden;
		EndFrame( nullptr, false );
		return true;
	}

	D3DSURFACE_DESC d[2] = {};
	if ( !surfaces[0] || !surfaces[1] || FAILED( surfaces[0]->GetDesc( &d[0] ) ) ||
		 FAILED( surfaces[1]->GetDesc( &d[1] ) ) || d[0].Width != d[1].Width ||
		 d[0].Height != d[1].Height || !EnsureSwapchain( d[0].Width * 2, d[0].Height ) )
	{
		++m_nFailed;
		EndFrame( nullptr, false );
		return false;
	}

	static bool acquireReported = false, waitReported = false, copyReported = false;
	if ( !m_scAcquired )
	{
		QueueLock lock( m_dxvk );
		RuntimeCall call( "xrAcquireSwapchainImage" );
		m_scAcquired = Ok( xrAcquireSwapchainImage( m_swapchain, nullptr, &m_scIndex ),
						   "xrAcquireSwapchainImage", &acquireReported );
	}
	XrResult r = XR_ERROR_CALL_ORDER_INVALID;
	if ( m_scAcquired )
	{
		// Bounded: an image not free after a second stays acquired and is
		// waited for again next frame, since it may not be released unwaited.
		XrSwapchainImageWaitInfo wait = { XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
		wait.timeout = 1000000000;
		RuntimeCall call( "xrWaitSwapchainImage" );
		r = xrWaitSwapchainImage( m_swapchain, &wait );
		if ( r == XR_TIMEOUT_EXPIRED )
			LogWarn( "openxr: the runtime kept every swapchain image for a second" );
		else
			Ok( r, "xrWaitSwapchainImage", &waitReported );
	}
	if ( r != XR_SUCCESS || m_scIndex >= m_scImages.size() )
	{
		++m_nFailed;
		EndFrame( nullptr, false );
		return false;
	}

	D3D9VRExternalImage dst = {};
	dst.Image = (uint64_t)m_scImages[m_scIndex].image;
	dst.Format = (uint32_t)m_scFormat;
	dst.Width = m_scW;
	dst.Height = m_scH;
	bool copied = true;
	XrRect2Di rects[2];
	const int w = (int)d[0].Width, h = (int)d[0].Height;
	for ( int eye = 0; eye < 2; ++eye )
	{
		const HRESULT hr =
			m_dxvk->CopySurfaceToImage( surfaces[eye], &dst, eye * w, 0, FALSE );
		if ( FAILED( hr ) )
		{
			copied = false;
			if ( !copyReported )
				LogError( "openxr: copying eye %d to the headset failed (hr=0x%08lX, %dx%d, "
						  "format %d, multisample %d)",
						  eye, (unsigned long)hr, w, h, (int)d[eye].Format,
						  (int)d[eye].MultiSampleType );
			copyReported = true;
		}
		const EyeBounds& b = bounds[eye];
		const int x0 = (int)( b.uMin * w + 0.5f ), x1 = (int)( b.uMax * w + 0.5f );
		const int y0 = (int)( b.vMin * h + 0.5f ), y1 = (int)( b.vMax * h + 0.5f );
		rects[eye].offset = { eye * w + x0, y0 };
		rects[eye].extent = { x1 - x0, y1 - y0 };
	}

	const bool shown = EndFrame( copied ? rects : nullptr, true );
	if ( shown )
	{
		if ( m_nLayers++ == 0 && m_seenVisible )
			LogTrace( "openxr: frame shown" );
		static bool first = true;
		if ( first )
		{
			first = false;
			Log( "openxr: first stereo pair submitted (%dx%d per eye; left shows %d,%d %dx%d, "
				 "right %d,%d %dx%d)",
				 w, h, rects[0].offset.x, rects[0].offset.y, rects[0].extent.width,
				 rects[0].extent.height, rects[1].offset.x, rects[1].offset.y,
				 rects[1].extent.width, rects[1].extent.height );
		}
	}
	else
		++m_nFailed;
	m_submitSum += NowMs() - t0;
	return shown;
}

//-----------------------------------------------------------------------------
// Controllers. The same six physical controls as the OpenVR manifest, bound on
// both hands; what they mean is decided by role in UpdateInput.
//-----------------------------------------------------------------------------
XrPath OpenXRBackend::Path( const char* text )
{
	XrPath p = XR_NULL_PATH;
	xrStringToPath( g_xr.instance, text, &p );
	return p;
}

XrAction OpenXRBackend::MakeAction( const char* name, const char* label, XrActionType type )
{
	XrActionCreateInfo info = { XR_TYPE_ACTION_CREATE_INFO };
	strcpy_s( info.actionName, name );
	strcpy_s( info.localizedActionName, label );
	info.actionType = type;
	info.countSubactionPaths = 2;
	info.subactionPaths = m_handPath;
	XrAction action = XR_NULL_HANDLE;
	if ( !Ok( xrCreateAction( m_actionSet, &info, &action ), name ) )
		return XR_NULL_HANDLE;
	return action;
}

bool OpenXRBackend::CreateActions()
{
	XrActionSetCreateInfo set = { XR_TYPE_ACTION_SET_CREATE_INFO };
	strcpy_s( set.actionSetName, "sinvr" );
	strcpy_s( set.localizedActionSetName, "SiN Episodes VR" );
	if ( !Ok( xrCreateActionSet( g_xr.instance, &set, &m_actionSet ), "xrCreateActionSet" ) )
		return false;

	m_handPath[kHandLeft] = Path( "/user/hand/left" );
	m_handPath[kHandRight] = Path( "/user/hand/right" );
	m_actStick = MakeAction( "stick", "Thumbstick", XR_ACTION_TYPE_VECTOR2F_INPUT );
	m_actStickClick = MakeAction( "stick_click", "Thumbstick click", XR_ACTION_TYPE_BOOLEAN_INPUT );
	m_actTrigger = MakeAction( "trigger", "Trigger", XR_ACTION_TYPE_FLOAT_INPUT );
	m_actGrip = MakeAction( "grip", "Grip", XR_ACTION_TYPE_FLOAT_INPUT );
	m_actA = MakeAction( "button_a", "Lower button (A or X)", XR_ACTION_TYPE_BOOLEAN_INPUT );
	m_actB = MakeAction( "button_b", "Upper button (B or Y)", XR_ACTION_TYPE_BOOLEAN_INPUT );
	m_actPose = MakeAction( "hand_pose", "Hand pose", XR_ACTION_TYPE_POSE_INPUT );
	m_actHaptic = MakeAction( "haptic", "Vibration", XR_ACTION_TYPE_VIBRATION_OUTPUT );

	// One path a profile does not define and the runtime rejects the WHOLE
	// profile, so each lists only what the specification gives it.
	struct Binding
	{
		XrAction action;
		const char* left;
		const char* right;
	};
	const Binding pose = { m_actPose, "/input/grip/pose", "/input/grip/pose" };
	const Binding haptic = { m_actHaptic, "/output/haptic", "/output/haptic" };
	const Binding stick = { m_actStick, "/input/thumbstick", "/input/thumbstick" };
	const Binding click = { m_actStickClick, "/input/thumbstick/click", "/input/thumbstick/click" };
	const Binding trigger = { m_actTrigger, "/input/trigger/value", "/input/trigger/value" };
	const Binding squeeze = { m_actGrip, "/input/squeeze/value", "/input/squeeze/value" };
	const Binding squeezeClick = { m_actGrip, "/input/squeeze/click", "/input/squeeze/click" };
	const Binding xa = { m_actA, "/input/x/click", "/input/a/click" };
	const Binding yb = { m_actB, "/input/y/click", "/input/b/click" };
	const Binding menuB = { m_actB, "/input/menu/click", "/input/menu/click" };

	struct Profile
	{
		const char* path;
		bool offered;
		std::vector<Binding> bindings;
	};
	const Profile profiles[] = {
		{ "/interaction_profiles/oculus/touch_controller", true,
		  { stick, click, trigger, squeeze, xa, yb, pose, haptic } },
		{ "/interaction_profiles/hp/mixed_reality_controller", g_xr.hpController,
		  { stick, click, trigger, squeeze, xa, yb, pose, haptic } },
		{ "/interaction_profiles/valve/index_controller", true,
		  { stick, click, trigger, squeeze,
			{ m_actA, "/input/a/click", "/input/a/click" },
			{ m_actB, "/input/b/click", "/input/b/click" }, pose, haptic } },
		// The older WMR controllers have no face buttons: the trackpad press
		// is the lower one, the menu button the upper.
		{ "/interaction_profiles/microsoft/motion_controller", true,
		  { stick, click, trigger, squeezeClick,
			{ m_actA, "/input/trackpad/click", "/input/trackpad/click" }, menuB, pose, haptic } },
		// As in bindings_vive_controller.json.
		{ "/interaction_profiles/htc/vive_controller", true,
		  { { m_actStick, "/input/trackpad", "/input/trackpad" },
			{ m_actStickClick, "/input/trackpad/click", "/input/trackpad/click" }, trigger,
			squeezeClick, menuB, pose, haptic } },
		{ "/interaction_profiles/khr/simple_controller", true,
		  { { m_actTrigger, "/input/select/click", "/input/select/click" }, menuB, pose, haptic } },
	};
	for ( const Profile& p : profiles )
	{
		if ( !p.offered )
			continue;
		std::vector<XrActionSuggestedBinding> list;
		for ( const Binding& b : p.bindings )
		{
			if ( b.action == XR_NULL_HANDLE )
				continue;
			list.push_back( { b.action, Path( ( std::string( "/user/hand/left" ) + b.left ).c_str() ) } );
			list.push_back( { b.action, Path( ( std::string( "/user/hand/right" ) + b.right ).c_str() ) } );
		}
		XrInteractionProfileSuggestedBinding info = {
			XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING };
		info.interactionProfile = Path( p.path );
		info.countSuggestedBindings = (uint32_t)list.size();
		info.suggestedBindings = list.data();
		const XrResult r = xrSuggestInteractionProfileBindings( g_xr.instance, &info );
		Log( "openxr: bindings for %s: %s", p.path,
			 XR_SUCCEEDED( r ) ? "accepted" : xrboot::ResultName( g_xr.instance, r ) );
	}
	return true;
}

void OpenXRBackend::AttachActions()
{
	if ( !CreateActions() )
		return;
	XrSessionActionSetsAttachInfo attach = { XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO };
	attach.countActionSets = 1;
	attach.actionSets = &m_actionSet;
	if ( !Ok( xrAttachSessionActionSets( m_session, &attach ), "xrAttachSessionActionSets" ) )
		return;
	for ( int hand = 0; hand < 2 && m_actPose != XR_NULL_HANDLE; ++hand )
	{
		XrActionSpaceCreateInfo space = { XR_TYPE_ACTION_SPACE_CREATE_INFO };
		space.action = m_actPose;
		space.subactionPath = m_handPath[hand];
		space.poseInActionSpace.orientation.w = 1.0f;
		Ok( xrCreateActionSpace( m_session, &space, &m_handSpace[hand] ), "xrCreateActionSpace" );
	}
	m_attached = true;
	m_profileDirty = true;
}

void OpenXRBackend::ReadProfiles()
{
	m_profileDirty = false;
	for ( int hand = 0; hand < 2; ++hand )
	{
		XrInteractionProfileState state = { XR_TYPE_INTERACTION_PROFILE_STATE };
		char text[XR_MAX_PATH_LENGTH] = "";
		if ( XR_SUCCEEDED( xrGetCurrentInteractionProfile( m_session, m_handPath[hand], &state ) ) &&
			 state.interactionProfile != XR_NULL_PATH )
		{
			uint32_t length = 0;
			xrPathToString( g_xr.instance, state.interactionProfile, sizeof( text ), &length, text );
		}
		if ( strcmp( text, m_profile[hand] ) == 0 )
			continue;
		strcpy_s( m_profile[hand], text );
		m_kind[hand] = !text[0]									? kCtrlNone
					   : strstr( text, "oculus/touch" )			? kCtrlTouch
					   : strstr( text, "valve/index" )			? kCtrlIndex
					   : strstr( text, "microsoft/motion" )		? kCtrlWmr
					   : strstr( text, "hp/mixed_reality" )		? kCtrlWmr
					   : strstr( text, "htc/vive_controller" )	? kCtrlVive
																: kCtrlSimple;
		float deg, t[3];
		const bool known = GripRel( m_kind[hand], hand, deg, t );
		Log( "openxr: %s controller profile: %s | grip pose %s", hand ? "right" : "left",
			 text[0] ? text : "(none)",
			 !text[0]						? "-"
			 : m_kind[hand] == kCtrlIndex	? "moved to OpenVR's frame by the hand-grip offset "
											  "(unmeasured: the hands may sit slightly off)"
			 : known						? "moved to OpenVR's frame, which the hands are tuned for"
											: "NOT converted: no offset known, hands may sit off" );
	}
}

bool OpenXRBackend::Button( XrAction action, int hand )
{
	if ( action == XR_NULL_HANDLE )
		return false;
	XrActionStateGetInfo get = { XR_TYPE_ACTION_STATE_GET_INFO };
	get.action = action;
	get.subactionPath = m_handPath[hand];
	XrActionStateBoolean s = { XR_TYPE_ACTION_STATE_BOOLEAN };
	return XR_SUCCEEDED( xrGetActionStateBoolean( m_session, &get, &s ) ) && s.isActive &&
		   s.currentState;
}

float OpenXRBackend::Analog( XrAction action, int hand )
{
	if ( action == XR_NULL_HANDLE )
		return 0.0f;
	XrActionStateGetInfo get = { XR_TYPE_ACTION_STATE_GET_INFO };
	get.action = action;
	get.subactionPath = m_handPath[hand];
	XrActionStateFloat s = { XR_TYPE_ACTION_STATE_FLOAT };
	if ( XR_FAILED( xrGetActionStateFloat( m_session, &get, &s ) ) || !s.isActive )
		return 0.0f;
	return s.currentState;
}

void OpenXRBackend::Stick( int hand, float& x, float& y )
{
	x = y = 0.0f;
	if ( m_actStick == XR_NULL_HANDLE )
		return;
	XrActionStateGetInfo get = { XR_TYPE_ACTION_STATE_GET_INFO };
	get.action = m_actStick;
	get.subactionPath = m_handPath[hand];
	XrActionStateVector2f s = { XR_TYPE_ACTION_STATE_VECTOR2F };
	if ( XR_FAILED( xrGetActionStateVector2f( m_session, &get, &s ) ) || !s.isActive )
		return;
	// The 10% round deadzone the OpenVR bindings set.
	const float len = sqrtf( s.currentState.x * s.currentState.x +
							 s.currentState.y * s.currentState.y );
	if ( len <= 0.1f )
		return;
	const float k = ( ( len < 1.0f ? len : 1.0f ) - 0.1f ) / 0.9f / len;
	x = s.currentState.x * k;
	y = s.currentState.y * k;
}

// The layout is OpenVRBackend::UpdateInput's -- change them together.
void OpenXRBackend::UpdateInput()
{
	m_input = VRInputState();
	m_inputActive = false;
	if ( m_attached && m_running && m_state == XR_SESSION_STATE_FOCUSED )
	{
		XrActiveActionSet active = { m_actionSet, XR_NULL_PATH };
		XrActionsSyncInfo sync = { XR_TYPE_ACTIONS_SYNC_INFO };
		sync.countActiveActionSets = 1;
		sync.activeActionSets = &active;
		static bool reported = false;
		const XrResult r = xrSyncActions( m_session, &sync );
		m_inputActive = Ok( r, "xrSyncActions", &reported ) && r == XR_SUCCESS;
	}
	if ( !m_inputActive )
	{
		m_phys[0] = m_phys[1] = Physical();
		return;
	}
	if ( m_profileDirty )
		ReadProfiles();

	Physical was[2] = { m_phys[0], m_phys[1] };
	for ( int hand = 0; hand < 2; ++hand )
	{
		Physical& p = m_phys[hand];
		p.trigger = Analog( m_actTrigger, hand );
		p.grip = Analog( m_actGrip, hand );
		// Released lower than it is pressed, so a finger resting on the edge
		// does not chatter.
		p.triggerHeld = p.trigger > ( was[hand].triggerHeld ? 0.4f : 0.55f );
		p.gripHeld = p.grip > ( was[hand].gripHeld ? 0.4f : 0.55f );
		p.a = Button( m_actA, hand );
		p.b = Button( m_actB, hand );
		p.click = Button( m_actStickClick, hand );
	}

	const int W = m_settings.leftHanded ? kHandLeft : kHandRight;
	const int O = ( W == kHandLeft ) ? kHandRight : kHandLeft;
	const int moveHand = ThumbsticksSwapped() ? kHandRight : kHandLeft;
	const int turnHand = ( moveHand == kHandLeft ) ? kHandRight : kHandLeft;
	VRInputState& s = m_input;
	Stick( moveHand, s.moveX, s.moveY );
	Stick( turnHand, s.turnX, s.turnY );
	s.weaponTrigger = m_phys[W].triggerHeld;
	s.offTrigger = m_phys[O].triggerHeld;
	s.weaponGrip = m_phys[W].gripHeld;
	s.weaponGripPressed = m_phys[W].gripHeld && !was[W].gripHeld;
	s.offHandGrip = m_phys[O].gripHeld;
	s.offHandGripPressed = m_phys[O].gripHeld && !was[O].gripHeld;
	s.attack = s.weaponTrigger;
	s.attack2 = s.weaponTrigger && s.weaponGrip;
	// One jump button: under the thumb that is not walking, so it works on the run.
	s.jump = m_phys[turnHand].a;
	s.reload = m_phys[W].b;
	s.weaponMenu = m_phys[O].b;
	s.use = s.offHandGrip;
	s.nextWeapon = s.weaponGripPressed;
	s.moveClickPressed = m_phys[moveHand].click && !was[moveHand].click;
	s.turnClickPressed = m_phys[turnHand].click && !was[turnHand].click;
	s.recenter = s.moveClickPressed;
	s.menu = s.turnClickPressed;
	s.valid = true;
}

bool OpenXRBackend::Vibrate( int hand, float seconds, float frequency, float amplitude )
{
	if ( !m_inputActive || m_actHaptic == XR_NULL_HANDLE || seconds <= 0.0f || amplitude <= 0.0f )
		return false;
	XrHapticVibration v = { XR_TYPE_HAPTIC_VIBRATION };
	v.duration = (XrDuration)( (double)seconds * 1.0e9 );
	v.frequency = frequency;
	v.amplitude = amplitude > 1.0f ? 1.0f : amplitude;
	XrHapticActionInfo info = { XR_TYPE_HAPTIC_ACTION_INFO };
	info.action = m_actHaptic;
	info.subactionPath = m_handPath[( hand == kHandRight ) ? kHandRight : kHandLeft];
	static bool reported = false;
	return Ok( xrApplyHapticFeedback( m_session, &info, (const XrHapticBaseHeader*)&v ),
			   "xrApplyHapticFeedback", &reported );
}

// OpenXR 1.0 has no equivalent of SteamVR's finger summary, so the curl comes
// from the trigger and grip, which is what SteamVR itself animates for
// controllers without finger sensors.
bool OpenXRBackend::FingerCurl( int hand, float curl[5] ) const
{
	if ( !m_inputActive )
		return false;
	const Physical& p = m_phys[( hand == kHandRight ) ? kHandRight : kHandLeft];
	curl[0] = 0.4f + 0.4f * p.grip;
	curl[1] = 0.2f + 0.8f * p.trigger;
	for ( int f = 2; f < 5; ++f )
		curl[f] = 0.3f + 0.7f * p.grip;
	return true;
}

bool OpenXRBackend::Update()
{
	m_hmd.valid = false;
	m_hands[0] = m_hands[1] = ControllerPose();
	if ( m_session == XR_NULL_HANDLE )
	{
		m_input = VRInputState();
		return false;
	}
	UpdateInput();

	for ( int hand = 0; hand < kHandCount; ++hand )
	{
		const Located& l = m_handNext[hand];
		const int why = l.valid ? 0 : 1;
		if ( why != m_handWhy[hand] && ( m_inputActive || !why ) )
		{
			m_handWhy[hand] = why;
			if ( why )
				LogWarn( "openxr: %s controller NOT TRACKED -- off, asleep or out of view",
						 hand ? "right" : "left" );
			else
				Log( "openxr: %s controller TRACKING", hand ? "right" : "left" );
		}
		if ( !l.valid )
			continue;
		ControllerPose& c = m_hands[hand];
		ToSourcePose( l.pose, m_settings.worldScale, c.angles, c.position );
		c.velocity.x = -l.velocity.z * m_settings.worldScale;
		c.velocity.y = -l.velocity.x * m_settings.worldScale;
		c.velocity.z = l.velocity.y * m_settings.worldScale;
		c.valid = true;
	}

	if ( !m_headNext.valid )
		return false;
	ToSourcePose( m_headNext.pose, m_settings.worldScale, m_hmd.angles, m_hmd.position );
	m_hmd.valid = true;
	return true;
}

void OpenXRBackend::LogSubmitSafety()
{
	const unsigned int n = m_nFrames;
	Log( "openxr: session %s%s | since last: %u frame(s), %u shown, %u not wanted by the "
		 "runtime, %u failed, %u late | xrWaitFrame avg %.1f max %.1f ms, submit avg %.1f ms | "
		 "refresh %.1f Hz",
		 StateName( m_state ), m_running ? "" : " (not running)", n, m_nLayers, m_nHidden,
		 m_nFailed, m_nLate, n ? m_waitSum / n : 0.0, m_waitMax, n ? m_submitSum / n : 0.0,
		 m_frame.predictedDisplayPeriod > 0 ? 1.0e9 / (double)m_frame.predictedDisplayPeriod : 0.0 );
	m_nFrames = m_nLayers = m_nHidden = m_nFailed = m_nLate = 0;
	m_waitSum = m_waitMax = m_submitSum = 0.0;
}

} // namespace

void ConfigureVRRuntime( const char* runtime, const char* runtimeJson, bool submitFrames )
{
	g_cfgRuntime = ( runtime && *runtime ) ? runtime : "openvr";
	wchar_t wide[MAX_PATH] = {};
	if ( runtimeJson && *runtimeJson )
		MultiByteToWideChar( CP_ACP, 0, runtimeJson, -1, wide, MAX_PATH - 1 );
	g_cfgRuntimeJson = wide;
	g_cfgSubmitFrames = submitFrames;
	InterlockedExchange( &g_bootConfigured, 1 );
}

IVRBackend* CreateVRBackend()
{
	// DXVK normally asked seconds ago. If not, give it a little longer.
	const bool wanted = _stricmp( g_cfgRuntime.c_str(), "openvr" ) != 0;
	for ( int i = 0; wanted && i < 250 && g_bootState == kBootNotAsked; ++i )
	{
		// Held for the whole start-up, so this waits for one that is running.
		AcquireSRWLockExclusive( &g_bootLock );
		ReleaseSRWLockExclusive( &g_bootLock );
		if ( g_bootState == kBootNotAsked )
			Sleep( 20 );
	}

	// Decided here for good: a request arriving after this gets a no, or DXVK
	// would set itself up for OpenXR underneath an OpenVR backend.
	AcquireSRWLockExclusive( &g_bootLock );
	const LONG state = g_bootState;
	if ( state == kBootNotAsked )
		InterlockedExchange( &g_bootState, kBootNotWanted );
	ReleaseSRWLockExclusive( &g_bootLock );

	if ( state == kBootReady )
		return new OpenXRBackend();
	if ( state == kBootNotAsked && wanted )
		LogWarn( "openxr: d3d9.dll never asked for OpenXR -- it is older than this sinvr.dll, or "
				 "not the SiN VR build. Copy d3d9.dll from the same release. Using OpenVR." );
	else if ( state == kBootFailed )
		LogWarn( "openxr: did not start (see above) -- falling back to OpenVR" );
	return CreateOpenVRBackend();
}

} // namespace sinvr

//-----------------------------------------------------------------------------
// Called by our d3d9.dll (dxvk_openxr.cpp) just before it creates a Vulkan
// instance, on the game's thread. Non-zero: OpenXR is in use and these are the
// Vulkan extensions the runtime needs. Later calls repeat the first answer.
//-----------------------------------------------------------------------------
extern "C" __declspec( dllexport ) int __cdecl SinVRXrVulkanExtensions( const char** instanceExts,
																		const char** deviceExts )
{
	using namespace sinvr;
	AcquireSRWLockExclusive( &g_bootLock );
	if ( g_bootState == kBootNotAsked )
	{
		const bool ready = BootRuntime();
		const bool wanted = _stricmp( g_cfgRuntime.c_str(), "openxr" ) == 0;
		InterlockedExchange( &g_bootState, ready ? kBootReady : ( wanted ? kBootFailed : kBootNotWanted ) );
	}
	const bool ready = g_bootState == kBootReady;
	ReleaseSRWLockExclusive( &g_bootLock );
	if ( ready )
	{
		*instanceExts = g_instanceExts.c_str();
		*deviceExts = g_deviceExts.c_str();
	}
	return ready ? 1 : 0;
}
