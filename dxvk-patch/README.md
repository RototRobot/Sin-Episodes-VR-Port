# DXVK patch

Everything SiN VR changes in DXVK. **`sinvr-dxvk-3.1.patch` is the complete set**,
32 files, against the DXVK `v3.1` tag: the VR interface below, the oversized
window, OpenXR startup, and single-pass stereo (which also touches the
`dxbc-spirv` submodule). Applied to a clean checkout it reproduces the source of
the shipped `d3d9.dll` exactly.

`d3d9_vr.h` and `d3d9_vr.cpp` are copies of the two main files in it, for reading.

## Why

OpenVR cannot accept a D3D9 texture — it takes D3D11, OpenGL or Vulkan. Since
DXVK already *is* Vulkan underneath, the eye buffers exist as `VkImage`s
already; they just aren't reachable through the D3D9 API. `IDirect3DVR9` exposes
them, so submission is zero-copy: no readback, no D3D9Ex shared surfaces.

`D3D9_TEXTURE_VR_DESC` is laid out to match the leading members of
`vr::VRVulkanTextureData_t`, so a filled desc goes straight to
`IVRCompositor::Submit`.

## Apply

```
git clone --recursive --branch v3.1 https://github.com/doitsujin/dxvk dxvk-sinvr
cd dxvk-sinvr
git apply ../dxvk-patch/sinvr-dxvk-3.1.patch
```

Then run `build_dxvk.bat` from the folder above.

## Provenance

Adapted for **DXVK 3.0.2** from the equivalent file in L4D2VR's **DXVK 2.6.1**
fork (`dxvk_new/src/d3d9/d3d9_vr.cpp`). Differences:

| | L4D2VR | here |
|---|---|---|
| Coupling | `#include "L4D2VR/game.h"`, reads mod globals | none — pure handle accessor |
| Device lock | `LockDeviceExclusive()` (their addition) | `LockDevice()` (stock 3.0.2) |
| Methods | 12, incl. overlay drawing and frame ownership | 7 |
| Consumer | mod compiled *into* d3d9.dll | separate `sinvr.dll` via `GetProcAddress` |

Verified present in DXVK 3.0.2: `D3D9CommonTexture::{Device,Desc,GetImage,
GetFormatMapping,GetMappingBufferSequenceNumber}`, `DxvkDevice::{handle,adapter,
instance,queues,lockSubmission,unlockSubmission,waitForIdle}`,
`D3D9DeviceEx::{LockDevice,Flush,SynchronizeCsThread,TransformImage,
WaitForResource}`, `DxvkImageCreateInfo::{sampleCount,mipLevels,numLayers,layout}`.

## The submission-queue lock matters

`VkQueue` is externally synchronized and DXVK's submit thread uses it too, so it
must be held across an OpenVR submit or the two race. `LockSubmissionQueue()`
drains the CS thread under the device lock, then takes the queue gate — after
which the device lock can be released, so the game may record the next frame
while the compositor consumes this one.
