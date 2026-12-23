#include "../dxvk/dxvk_include.h"

#include "d3d9_vr.h"

#include "d3d9_include.h"
#include "d3d9_surface.h"
#include "d3d9_device.h"

namespace dxvk {

  class D3D9VR final : public ComObjectClamp<IDirect3DVR9> {

  public:

    D3D9VR(IDirect3DDevice9* pDevice)
      : m_device(static_cast<D3D9DeviceEx*>(pDevice)) {
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(
            REFIID  riid,
            void**  ppvObject) {
      if (ppvObject == nullptr)
        return E_POINTER;

      *ppvObject = nullptr;

      if (riid == __uuidof(IUnknown)
       || riid == __uuidof(IDirect3DVR9)) {
        *ppvObject = ref(this);
        return S_OK;
      }

      Logger::warn("D3D9VR::QueryInterface: Unknown interface query");
      return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE GetVRDesc(
            IDirect3DSurface9*    pSurface,
            D3D9_TEXTURE_VR_DESC* pDesc) {
      if (unlikely(pSurface == nullptr || pDesc == nullptr))
        return D3DERR_INVALIDCALL;

      D3D9Surface* surface = static_cast<D3D9Surface*>(pSurface);
      const auto* tex = surface->GetCommonTexture();

      if (unlikely(tex == nullptr))
        return D3DERR_INVALIDCALL;

      const auto& image = tex->GetImage();
      if (unlikely(image == nullptr))
        return D3DERR_INVALIDCALL;

      // Before the handle leaves DXVK. See PinImage.
      if (image->canRelocate())
        PinImage(image);

      const auto* desc   = tex->Desc();
      const auto& device = tex->Device()->GetDXVKDevice();

      // OpenVR types VkImage as a uint64_t in its Vulkan texture data.
      pDesc->Image            = uint64_t(image->handle());
      pDesc->Device           = device->handle();
      pDesc->PhysicalDevice   = device->adapter()->handle();
      pDesc->Instance         = device->instance()->handle();
      pDesc->Queue            = device->queues().graphics.queueHandle;
      pDesc->QueueFamilyIndex = device->queues().graphics.queueFamily;

      pDesc->Width            = desc->Width;
      pDesc->Height           = desc->Height;
      // 3.0.2 renamed this: D3D9_VK_FORMAT_MAPPING::FormatColor became ::Format
      // (with ::FormatSrgb alongside it). L4D2VR's 2.6.1 fork still uses the old
      // name. Submit the linear format -- OpenVR is told the colour space
      // separately, via Texture_t::eColorSpace.
      pDesc->Format           = tex->GetFormatMapping().Format;
      pDesc->SampleCount      = uint32_t(image->info().sampleCount);

      return D3D_OK;
    }

    HRESULT STDMETHODCALLTYPE TransferSurface(
            IDirect3DSurface9* pSurface,
            BOOL               waitResourceIdle) {
      if (unlikely(pSurface == nullptr))
        return D3DERR_INVALIDCALL;

      D3D9DeviceLock lock = m_device->LockDeviceExclusive();

      auto* tex = static_cast<D3D9Surface*>(pSurface)->GetCommonTexture();
      if (unlikely(tex == nullptr))
        return D3DERR_INVALIDCALL;

      const auto& image = tex->GetImage();
      if (unlikely(image == nullptr))
        return D3DERR_INVALIDCALL;

      VkImageSubresourceRange subresources = {
        VK_IMAGE_ASPECT_COLOR_BIT,
        0, image->info().mipLevels,
        0, image->info().numLayers
      };

      m_device->TransformImage(
        tex, &subresources,
        image->info().layout,
        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

      if (waitResourceIdle)
        m_device->WaitForResource(*image, tex->GetMappingBufferSequenceNumber(0u), D3DLOCK_READONLY);

      return D3D_OK;
    }

    HRESULT STDMETHODCALLTYPE LockDevice() {
      m_lock = m_device->LockDeviceExclusive();
      return D3D_OK;
    }

    HRESULT STDMETHODCALLTYPE UnlockDevice() {
      m_lock = D3D9DeviceLock();
      return D3D_OK;
    }

    HRESULT STDMETHODCALLTYPE LockSubmissionQueue() {
      // Drain DXVK's CPU command stream while no other D3D9 call can append to
      // it, then take the queue's external-synchronization gate. After this
      // returns the device lock may be released -- the game can record the next
      // frame, but DXVK's submit thread cannot touch VkQueue until the eye
      // textures have gone to the compositor.
      D3D9DeviceLock lock = m_device->LockDeviceExclusive();
      m_device->Flush();
      m_device->SynchronizeCsThread(DxvkCsThread::SynchronizeAll);
      m_device->GetDXVKDevice()->lockSubmission();
      return D3D_OK;
    }

    HRESULT STDMETHODCALLTYPE UnlockSubmissionQueue() {
      m_device->GetDXVKDevice()->unlockSubmission();
      return D3D_OK;
    }

    HRESULT STDMETHODCALLTYPE WaitDeviceIdle() {
      // Callable from the present path while the game's material thread is
      // live. The D3D9 command chunk is device-owned mutable state, so flushing
      // without the same lock the draw calls use can race them.
      D3D9DeviceLock lock = m_device->LockDeviceExclusive();

      m_device->Flush();
      m_device->SynchronizeCsThread(DxvkCsThread::SynchronizeAll);
      m_device->GetDXVKDevice()->waitForIdle();
      return D3D_OK;
    }

    HRESULT STDMETHODCALLTYPE BeginStereoRecord(
            IDirect3DSurface9* pStereoTarget) {
      return m_device->StereoBeginRecord(pStereoTarget);
    }

    HRESULT STDMETHODCALLTYPE EndStereoRecord() {
      return m_device->StereoEndRecord();
    }

    HRESULT STDMETHODCALLTYPE ReplayStereo(
      const D3D9_STEREO_FRAME_DESC* pDesc) {
      return m_device->StereoReplay(pDesc);
    }

    HRESULT STDMETHODCALLTYPE GetStereoStats(
            D3D9_STEREO_STATS* pStats) {
      return m_device->StereoGetStats(pStats);
    }

    // ---- OpenXR --------------------------------------------------------------

    HRESULT STDMETHODCALLTYPE GetDeviceDesc(
            D3D9_VR_DEVICE_DESC* pDesc) {
      if (unlikely(pDesc == nullptr))
        return D3DERR_INVALIDCALL;

      const auto& device = m_device->GetDXVKDevice();

      pDesc->Instance         = device->instance()->handle();
      pDesc->PhysicalDevice   = device->adapter()->handle();
      pDesc->Device           = device->handle();
      pDesc->Queue            = device->queues().graphics.queueHandle;
      pDesc->QueueFamilyIndex = device->queues().graphics.queueFamily;
      pDesc->QueueIndex       = device->queues().graphics.queueIndex;
      return D3D_OK;
    }

    HRESULT STDMETHODCALLTYPE CopySurfaceToImage(
            IDirect3DSurface9*            pSurface,
      const D3D9_VR_EXTERNAL_IMAGE*       pDst,
            INT                           DstX,
            INT                           DstY,
            BOOL                          WaitForCopy) {
      if (unlikely(pSurface == nullptr || pDst == nullptr || !pDst->Image))
        return D3DERR_INVALIDCALL;

      D3D9DeviceLock lock = m_device->LockDeviceExclusive();

      auto* tex = static_cast<D3D9Surface*>(pSurface)->GetCommonTexture();
      if (unlikely(tex == nullptr))
        return D3DERR_INVALIDCALL;

      const Rc<DxvkImage> srcImage = tex->GetImage();
      if (unlikely(srcImage == nullptr
       || srcImage->info().sampleCount != VK_SAMPLE_COUNT_1_BIT))
        return D3DERR_INVALIDCALL;

      const VkExtent3D extent = srcImage->mipLevelExtent(0);

      if (unlikely(DstX < 0 || DstY < 0
       || uint32_t(DstX) + extent.width  > pDst->Width
       || uint32_t(DstY) + extent.height > pDst->Height))
        return D3DERR_INVALIDCALL;

      Rc<DxvkImage> dstImage = WrapExternalImage(*pDst);
      if (unlikely(dstImage == nullptr))
        return D3DERR_INVALIDCALL;

      const VkImageSubresourceLayers layers = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
      const VkFormat srcFormat = srcImage->info().format;

      if (LinearFormat(srcFormat) == LinearFormat(pDst->Format)) {
        // Same channel layout: the bits go across unchanged, which is what
        // is wanted even from UNORM to SRGB -- the game's back buffer holds
        // gamma-encoded colour in a UNORM image.
        m_device->EmitCs([
          cDstImage  = dstImage,
          cSrcImage  = srcImage,
          cLayers    = layers,
          cDstOffset = VkOffset3D { DstX, DstY, 0 },
          cExtent    = extent
        ] (DxvkContext* ctx) {
          ctx->copyImage(
            cDstImage, cLayers, cDstOffset,
            cSrcImage, cLayers, VkOffset3D { 0, 0, 0 },
            cExtent);
        });
      } else {
        // Different channel order (BGRA into RGBA): a blit. Reading the
        // source through its sRGB view when the destination is sRGB makes
        // the decode and the encode cancel, so the colours still match.
        if (!m_blitReported) {
          m_blitReported = true;
          Logger::warn(str::format("D3D9VR: source format ", srcFormat,
            " and swapchain format ", pDst->Format,
            " differ in layout; blitting instead of copying"));
        }

        const VkFormat srcSrgb = tex->GetFormatMapping().FormatSrgb;

        DxvkImageViewKey dstViewInfo;
        dstViewInfo.viewType   = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        dstViewInfo.usage      = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        dstViewInfo.format     = pDst->Format;
        dstViewInfo.aspects    = VK_IMAGE_ASPECT_COLOR_BIT;
        dstViewInfo.mipIndex   = 0;
        dstViewInfo.mipCount   = 1;
        dstViewInfo.layerIndex = 0;
        dstViewInfo.layerCount = 1;

        DxvkImageViewKey srcViewInfo = dstViewInfo;
        srcViewInfo.viewType   = VK_IMAGE_VIEW_TYPE_2D;
        srcViewInfo.usage      = VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        srcViewInfo.format     = (IsSrgbFormat(pDst->Format) && srcSrgb)
          ? srcSrgb : srcFormat;

        std::array<VkOffset3D, 2> dstOffsets = {{
          { DstX, DstY, 0 },
          { DstX + int32_t(extent.width), DstY + int32_t(extent.height), 1 } }};
        std::array<VkOffset3D, 2> srcOffsets = {{
          { 0, 0, 0 },
          { int32_t(extent.width), int32_t(extent.height), 1 } }};

        m_device->EmitCs([
          cDstView    = dstImage->createView(dstViewInfo),
          cSrcView    = srcImage->createView(srcViewInfo),
          cDstOffsets = dstOffsets,
          cSrcOffsets = srcOffsets
        ] (DxvkContext* ctx) {
          ctx->blitImageView(
            cDstView, cDstOffsets.data(),
            cSrcView, cSrcOffsets.data(),
            VK_FILTER_NEAREST);
        });
      }

      if (WaitForCopy) {
        m_device->WaitForResource(*dstImage,
          DxvkCsThread::SynchronizeAll, 0);
      }

      return D3D_OK;
    }

    HRESULT STDMETHODCALLTYPE ReleaseExternalImages() {
      if (m_externalImages.empty())
        return D3D_OK;

      // Nothing may still be reading or writing them when the runtime
      // destroys the swapchain behind these handles.
      D3D9DeviceLock lock = m_device->LockDeviceExclusive();

      m_device->Flush();
      m_device->SynchronizeCsThread(DxvkCsThread::SynchronizeAll);
      m_device->GetDXVKDevice()->waitForIdle();
      m_externalImages.clear();
      return D3D_OK;
    }

  private:

    static VkFormat LinearFormat(VkFormat Format) {
      switch (Format) {
        case VK_FORMAT_B8G8R8A8_SRGB: return VK_FORMAT_B8G8R8A8_UNORM;
        case VK_FORMAT_R8G8B8A8_SRGB: return VK_FORMAT_R8G8B8A8_UNORM;
        default:                      return Format;
      }
    }

    static bool IsSrgbFormat(VkFormat Format) {
      return LinearFormat(Format) != Format;
    }

    // DXVK only copies between images it knows, so each swapchain image is
    // imported once. shared makes DXVK return it to its default layout at
    // the end of every submission, which is the layout the runtime expects
    // it released in.
    Rc<DxvkImage> WrapExternalImage(const D3D9_VR_EXTERNAL_IMAGE& Image) {
      for (const auto& entry : m_externalImages) {
        if (entry.first == Image.Image)
          return entry.second;
      }

      DxvkImageCreateInfo info;
      info.type          = VK_IMAGE_TYPE_2D;
      info.format        = Image.Format;
      info.flags         = 0u;
      info.sampleCount   = VK_SAMPLE_COUNT_1_BIT;
      info.extent        = { Image.Width, Image.Height, 1u };
      info.numLayers     = 1u;
      info.mipLevels     = 1u;
      info.usage         = VK_IMAGE_USAGE_TRANSFER_DST_BIT
                         | VK_IMAGE_USAGE_TRANSFER_SRC_BIT
                         | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
                         | VK_IMAGE_USAGE_SAMPLED_BIT;
      info.stages        = VK_PIPELINE_STAGE_TRANSFER_BIT
                         | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT
                         | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
      info.access        = VK_ACCESS_TRANSFER_WRITE_BIT
                         | VK_ACCESS_TRANSFER_READ_BIT
                         | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
                         | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT
                         | VK_ACCESS_SHADER_READ_BIT;
      info.tiling        = VK_IMAGE_TILING_OPTIMAL;
      info.layout        = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      info.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      info.shared        = VK_TRUE;
      info.debugName     = "OpenXR swapchain image";

      Rc<DxvkImage> image = m_device->GetDXVKDevice()->importImage(
        info, VkImage(Image.Image), VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

      m_externalImages.emplace_back(Image.Image, image);
      Logger::info(str::format("D3D9VR: imported ", Image.Width, "x",
        Image.Height, " swapchain image, format ", Image.Format));
      return image;
    }

    // ---- A VkImage HANDED OUTSIDE DXVK MUST NOT MOVE -------------------------
    //
    // DXVK 2.5+ relocates images to defragment video memory, and to evict them
    // when over budget: a new VkImage is created, the contents copied, and the
    // old VkImage destroyed once DXVK's OWN work on it has finished. SteamVR's
    // work is not DXVK's. It copies from the handle GetVRDesc gave it -- so a
    // relocation leaves it copying from a destroyed image.
    //
    // That is the crash reported 2026-09-11 and 2026-09-21: ACCESS_VIOLATION
    // reading 0x1E0 in nvoglv32.dll, from vrclient.dll's vkCmdCopyImage. The
    // 09-21 minidump settled it: the copy's SOURCE -- our eye image -- was a
    // freed driver object (no vtable at +0, no memory bound), while SteamVR's
    // destination was intact.
    //
    // DXVK's own interop does this for the same reason (D3D11Device::LockImage):
    // stableGpuAddress takes the image out of relocation for good. Only the
    // stable-address bit is requested, so the fast path in
    // ensureImageCompatibility applies -- no barrier, no render pass ended --
    // and running it ahead of queued work on the high-priority queue is safe.
    // Synchronous, so the handle read after it is final.
    void PinImage(const Rc<DxvkImage>& image) {
      D3D9DeviceLock lock = m_device->LockDeviceExclusive();

      if (!image->canRelocate())
        return;

      auto chunk = m_device->AllocCsChunk();
      chunk->push([cImage = image] (DxvkContext* ctx) {
        DxvkImageUsageInfo usage;
        usage.stableGpuAddress = VK_TRUE;
        ctx->ensureImageCompatibility(cImage, usage);
      });
      m_device->InjectCsChunk(std::move(chunk), true);

      Logger::info(str::format("D3D9VR: pinned ", image->info().extent.width, "x",
        image->info().extent.height, " image against relocation -- it is being handed "
        "to the VR runtime", image->canRelocate() ? ", but it is STILL RELOCATABLE" : ""));
    }

    D3D9DeviceEx*  m_device;
    D3D9DeviceLock m_lock;

    std::vector<std::pair<uint64_t, Rc<DxvkImage>>> m_externalImages;
    bool m_blitReported = false;

  };

}

// Absent from builds without the single-pass methods, so sinvr.dll can tell
// whether calling them is safe before it touches the vtable.
// 2: View0 in the frame description, fixed-function draws corrected.
extern "C" uint32_t __stdcall SinVRStereoVersion() {
  return 2u;
}

// 1: GetDeviceDesc, CopySurfaceToImage, ReleaseExternalImages, and the OpenXR
// extension provider asking sinvr.dll for its lists.
extern "C" uint32_t __stdcall SinVROpenXRVersion() {
  return 1u;
}

extern "C" HRESULT __stdcall Direct3DCreateVR9(
        IDirect3DDevice9* pDevice,
        IDirect3DVR9**    ppInterface) {
  if (pDevice == nullptr || ppInterface == nullptr)
    return D3DERR_INVALIDCALL;

  // Whether D3DCREATE_MULTITHREADED was requested decides whether stock DXVK's
  // LockDevice() locks anything at all. The VR path no longer depends on it --
  // it uses LockDeviceExclusive -- but knowing which case we are in is the
  // difference between "that race was impossible" and "that race was wide open".
  const bool multithreaded =
    static_cast<dxvk::D3D9DeviceEx*>(pDevice)->IsDeviceMultithreaded();

  dxvk::Logger::info(multithreaded
    ? "D3D9VR: device is D3DCREATE_MULTITHREADED"
    : "D3D9VR: device is NOT D3DCREATE_MULTITHREADED -- "
      "stock LockDevice() locks nothing on this device");

  *ppInterface = new dxvk::D3D9VR(pDevice);
  return D3D_OK;
}
