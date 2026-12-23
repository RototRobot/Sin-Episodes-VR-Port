#pragma once

// IDirect3DVR9 -- hands the Vulkan handles behind a D3D9 surface to a VR runtime.
//
// OpenVR and OpenXR cannot accept a D3D9 texture. Because DXVK *is* Vulkan
// underneath, the eye buffers already exist as VkImages; this interface simply
// exposes them, so submission costs nothing -- no readback, no copy, and no
// D3D9Ex shared-surface workaround.
//
// The fields of D3D9_TEXTURE_VR_DESC are laid out to match the leading members
// of vr::VRVulkanTextureData_t exactly, so a filled desc can be handed straight
// to IVRCompositor::Submit.
//
// Adapted for DXVK 3.0.2 from the equivalent file in L4D2VR's DXVK 2.6.1 fork,
// trimmed to the handle-accessor role: that version calls back into the mod's
// own globals, which we deliberately avoid. SiN VR lives in its own DLL and
// reaches this interface through the exported Direct3DCreateVR9 below.

#include <d3d9.h>

#include "d3d9_stereo.h"

#define VK_USE_PLATFORM_WIN32_KHR 1
#include <vulkan/vulkan.h>
#undef VK_USE_PLATFORM_WIN32_KHR

struct D3D9_TEXTURE_VR_DESC {
  uint64_t         Image;            // VkImage, as uint64_t to match OpenVR
  VkDevice         Device;
  VkPhysicalDevice PhysicalDevice;
  VkInstance       Instance;
  VkQueue          Queue;
  uint32_t         QueueFamilyIndex;

  uint32_t         Width;
  uint32_t         Height;
  VkFormat         Format;
  uint32_t         SampleCount;
};

// Everything XrGraphicsBindingVulkanKHR wants to know about DXVK's device.
struct D3D9_VR_DEVICE_DESC {
  VkInstance       Instance;
  VkPhysicalDevice PhysicalDevice;
  VkDevice         Device;
  VkQueue          Queue;
  uint32_t         QueueFamilyIndex;
  uint32_t         QueueIndex;       // within the family
};

// A VkImage DXVK does not own: an OpenXR swapchain image. The runtime hands
// these out in COLOR_ATTACHMENT_OPTIMAL and wants them back that way.
struct D3D9_VR_EXTERNAL_IMAGE {
  uint64_t         Image;
  VkFormat         Format;
  uint32_t         Width;
  uint32_t         Height;
};

MIDL_INTERFACE("b1c3f2d4-5a6e-4f70-9c81-2d3e4f5a6b7c")
IDirect3DVR9 : public IUnknown {
  // Fills pDesc with the Vulkan handles backing pSurface.
  virtual HRESULT STDMETHODCALLTYPE GetVRDesc(
          IDirect3DSurface9*    pSurface,
          D3D9_TEXTURE_VR_DESC* pDesc) = 0;

  // Transitions the surface to TRANSFER_SRC_OPTIMAL, which is the layout the
  // compositor requires on submit. Pass TRUE to also wait for the resource.
  virtual HRESULT STDMETHODCALLTYPE TransferSurface(
          IDirect3DSurface9* pSurface,
          BOOL               waitResourceIdle) = 0;

  virtual HRESULT STDMETHODCALLTYPE LockDevice() = 0;
  virtual HRESULT STDMETHODCALLTYPE UnlockDevice() = 0;

  // VkQueue is externally synchronized and DXVK's submit thread also uses it,
  // so the queue must be held across an OpenVR submit or the two race.
  virtual HRESULT STDMETHODCALLTYPE LockSubmissionQueue() = 0;
  virtual HRESULT STDMETHODCALLTYPE UnlockSubmissionQueue() = 0;

  virtual HRESULT STDMETHODCALLTYPE WaitDeviceIdle() = 0;

  // ---- Single-pass stereo (SiN VR). Appended: the order above is ABI. ----
  //
  // Begin/End bracket eye 0's render. Every command in between is copied as it
  // runs; ReplayStereo runs the copies again with each vertex position
  // corrected for eye 1. pStereoTarget is the surface the eye is rendered into
  // (the backbuffer); draws into anything else are replayed unchanged. Call
  // ReplayStereo once per recorded pass, after eye 0's image has been copied
  // out. See d3d9_stereo.h.
  virtual HRESULT STDMETHODCALLTYPE BeginStereoRecord(
          IDirect3DSurface9* pStereoTarget) = 0;
  virtual HRESULT STDMETHODCALLTYPE EndStereoRecord() = 0;
  virtual HRESULT STDMETHODCALLTYPE ReplayStereo(
    const D3D9_STEREO_FRAME_DESC* pDesc) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetStereoStats(
          D3D9_STEREO_STATS* pStats) = 0;

  // ---- OpenXR (SiN VR). Appended: the order above is ABI. ----

  virtual HRESULT STDMETHODCALLTYPE GetDeviceDesc(
          D3D9_VR_DEVICE_DESC* pDesc) = 0;

  // Copies all of pSurface to (DstX, DstY) in the external image. With
  // WaitForCopy the call returns once the GPU has finished it. Must not be
  // called with the submission queue locked.
  virtual HRESULT STDMETHODCALLTYPE CopySurfaceToImage(
          IDirect3DSurface9*            pSurface,
    const D3D9_VR_EXTERNAL_IMAGE*       pDst,
          INT                           DstX,
          INT                           DstY,
          BOOL                          WaitForCopy) = 0;

  // Drops every wrapper made for an external image, after the GPU is done
  // with them. Call before the runtime destroys the swapchain, and not with
  // the submission queue locked.
  virtual HRESULT STDMETHODCALLTYPE ReleaseExternalImages() = 0;
};

#ifdef _MSC_VER
struct __declspec(uuid("b1c3f2d4-5a6e-4f70-9c81-2d3e4f5a6b7c")) IDirect3DVR9;
#else
__CRT_UUID_DECL(IDirect3DVR9, 0xb1c3f2d4, 0x5a6e, 0x4f70, 0x9c, 0x81, 0x2d, 0x3e, 0x4f, 0x5a, 0x6b, 0x7c);
#endif

// Exported from d3d9.dll. Resolve with GetProcAddress and pass the live device.
extern "C" HRESULT __stdcall Direct3DCreateVR9(
        IDirect3DDevice9* pDevice,
        IDirect3DVR9**    ppInterface);
