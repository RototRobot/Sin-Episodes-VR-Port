// ABI mirror of IDirect3DVR9, the interface our DXVK fork exports.
//
// The canonical definition lives in dxvk-patch/d3d9_vr.h. This copy uses opaque
// pointers instead of Vulkan types so the mod never needs vulkan.h, keeping
// sinvr.dll free of any DXVK or Vulkan SDK build dependency. Same discipline as
// the Source interface mirrors: layout must match exactly, nothing else.
//
// !! If d3d9_vr.h changes, change this too.
#pragma once

#include <windows.h>
#include <d3d9.h>

namespace sinvr {

// Field-for-field identical to D3D9_TEXTURE_VR_DESC, and deliberately also to
// the leading members of vr::VRVulkanTextureData_t, so it can be handed to
// IVRCompositor::Submit without translation.
struct D3D9VRTextureDesc
{
	uint64_t Image;            // VkImage
	void*    Device;           // VkDevice
	void*    PhysicalDevice;   // VkPhysicalDevice
	void*    Instance;         // VkInstance
	void*    Queue;            // VkQueue
	uint32_t QueueFamilyIndex;

	uint32_t Width;
	uint32_t Height;
	uint32_t Format;           // VkFormat
	uint32_t SampleCount;
};

// Single-pass stereo (dxvk-sinvr/src/d3d9/d3d9_stereo.h), copied verbatim.
// Matrices are row-major with column vectors, the layout of Source's VMatrix.
constexpr unsigned int kStereoMaxOverrides = 16;
constexpr uint32_t kStereoFlagView0 = 0x1u;      // View0 is filled in
constexpr unsigned int kStereoAbiVersion = 2;    // SinVRStereoVersion this layout needs

struct D3D9StereoOverride
{
	float Match[16];     // a view-projection matrix as the shaders see it
	float Delta[16];     // the clip-space correction to use for it
};

struct D3D9StereoFrameDesc
{
	float    Proj0[16];
	float    Proj1[16];
	float    EyeDelta[16];
	float    SkyDelta[16];
	float    Origin0[4];
	float    MainRadius;
	uint32_t Flags;
	uint32_t OverrideCount;
	float    Reserved;
	D3D9StereoOverride Overrides[kStereoMaxOverrides];
	float    View0[16];  // eye 0's main VIEW matrix; its rotation tells the skybox apart
};

struct D3D9StereoStats
{
	uint32_t Recorded;
	uint32_t Replayed;
	uint32_t Failed;
	uint32_t Overflow;
	uint32_t LastCommands;
	uint32_t LastDraws;
	uint32_t LastMonoDraws;
	uint32_t LastViews;
	uint32_t LastMain;
	uint32_t LastSky;
	uint32_t LastOther;
	uint32_t LastFixedFunc;      // corrected since ABI 2
	uint32_t LastOverride;
	uint32_t LastViewSpace;      // views drawn with VIEW = identity (camera-space particles)
	uint32_t LastPreTransformed; // screen-space fixed-function draws, unchanged
	uint32_t Reserved;
	float    SampleMain[16];
	float    SampleOther[16];
};

// OpenXR (D3D9_VR_DEVICE_DESC / D3D9_VR_EXTERNAL_IMAGE in d3d9_vr.h).
constexpr unsigned int kOpenXRAbiVersion = 1;    // SinVROpenXRVersion these need

struct D3D9VRDeviceDesc
{
	void*    Instance;
	void*    PhysicalDevice;
	void*    Device;
	void*    Queue;
	uint32_t QueueFamilyIndex;
	uint32_t QueueIndex;
};

struct D3D9VRExternalImage
{
	uint64_t Image;            // VkImage owned by the runtime
	uint32_t Format;           // VkFormat
	uint32_t Width;
	uint32_t Height;
};

// Mirrors IDirect3DVR9. Method order is the vtable contract.
struct IDirect3DVR9Mirror
{
	// IUnknown
	virtual HRESULT STDMETHODCALLTYPE QueryInterface( REFIID riid, void** ppv ) = 0;
	virtual ULONG   STDMETHODCALLTYPE AddRef() = 0;
	virtual ULONG   STDMETHODCALLTYPE Release() = 0;

	// IDirect3DVR9
	virtual HRESULT STDMETHODCALLTYPE GetVRDesc( IDirect3DSurface9* pSurface,
												 D3D9VRTextureDesc* pDesc ) = 0;
	virtual HRESULT STDMETHODCALLTYPE TransferSurface( IDirect3DSurface9* pSurface,
													   BOOL waitResourceIdle ) = 0;
	virtual HRESULT STDMETHODCALLTYPE LockDevice() = 0;
	virtual HRESULT STDMETHODCALLTYPE UnlockDevice() = 0;
	virtual HRESULT STDMETHODCALLTYPE LockSubmissionQueue() = 0;
	virtual HRESULT STDMETHODCALLTYPE UnlockSubmissionQueue() = 0;
	virtual HRESULT STDMETHODCALLTYPE WaitDeviceIdle() = 0;

	// Single-pass stereo. Appended; absent from older d3d9.dll builds, which is
	// why sinvr checks the DLL's version export before calling any of these.
	virtual HRESULT STDMETHODCALLTYPE BeginStereoRecord( IDirect3DSurface9* pStereoTarget ) = 0;
	virtual HRESULT STDMETHODCALLTYPE EndStereoRecord() = 0;
	virtual HRESULT STDMETHODCALLTYPE ReplayStereo( const D3D9StereoFrameDesc* pDesc ) = 0;
	virtual HRESULT STDMETHODCALLTYPE GetStereoStats( D3D9StereoStats* pStats ) = 0;

	// OpenXR. Appended; absent from older builds -- check SinVROpenXRVersion.
	// Neither of the last two may be called with the submission queue locked.
	virtual HRESULT STDMETHODCALLTYPE GetDeviceDesc( D3D9VRDeviceDesc* pDesc ) = 0;
	virtual HRESULT STDMETHODCALLTYPE CopySurfaceToImage( IDirect3DSurface9* pSurface,
														  const D3D9VRExternalImage* pDst,
														  INT dstX, INT dstY, BOOL waitForCopy ) = 0;
	virtual HRESULT STDMETHODCALLTYPE ReleaseExternalImages() = 0;
};

// Exported from our DXVK d3d9.dll as Direct3DCreateVR9 @39.
using Direct3DCreateVR9Fn = HRESULT( __stdcall* )( IDirect3DDevice9* pDevice,
												   IDirect3DVR9Mirror** ppInterface );

} // namespace sinvr
