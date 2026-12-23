// Loading OpenXR and choosing a runtime, shared by sinvr.dll and the launcher.
//
// Both have to reach the same answer: the launcher sizes the game window from
// the headset's recommended resolution, and the mod then submits to it.
//
// openxr_loader.dll is DELAY-loaded (see build.bat) and loaded by hand here,
// by full path. No OpenXR function may be called unless LoadLoader said yes --
// without the DLL the delay-load helper raises an exception.
//
// ---- WHICH RUNTIME A 32-BIT GAME GETS ---------------------------------------
//
// Windows keeps the active OpenXR runtime twice: HKLM\SOFTWARE\Khronos\OpenXR\1
// for 64-bit programs and the same key under WOW6432Node for 32-bit ones. They
// can differ, and the 32-bit one is often missing on PCs where every modern VR
// game works. Both are logged so a report shows it at once.
//
// Adapted from Tomb Raider: Legend VR's xr_runtime.cpp.
#pragma once

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

#include <openxr/openxr.h>

// winreg.h hides these below the Windows version the build targets.
#ifndef RRF_SUBKEY_WOW6464KEY
#define RRF_SUBKEY_WOW6464KEY 0x00010000
#endif
#ifndef RRF_SUBKEY_WOW6432KEY
#define RRF_SUBKEY_WOW6432KEY 0x00020000
#endif

namespace sinvr {
namespace xrboot {

using LogFn = void ( * )( const char* fmt, ... );

inline bool FileExists( const wchar_t* path )
{
	const DWORD a = GetFileAttributesW( path );
	return a != INVALID_FILE_ATTRIBUTES && !( a & FILE_ATTRIBUTE_DIRECTORY );
}

// The manifest registered for 32-bit or 64-bit programs; empty if none is.
inline std::wstring ActiveRuntime( bool for64bit )
{
	wchar_t path[MAX_PATH] = {};
	DWORD size = sizeof( path );
	const LSTATUS r = RegGetValueW( HKEY_LOCAL_MACHINE, L"SOFTWARE\\Khronos\\OpenXR\\1",
									L"ActiveRuntime",
									RRF_RT_REG_SZ | ( for64bit ? RRF_SUBKEY_WOW6464KEY
															   : RRF_SUBKEY_WOW6432KEY ),
									nullptr, path, &size );
	return r == ERROR_SUCCESS ? std::wstring( path ) : std::wstring();
}

// vr_runtime = openvr | openxr | auto.
//
// auto takes OpenXR only when a runtime other than SteamVR is registered for
// 32-bit programs. When it IS SteamVR both routes end in the same compositor,
// and the OpenVR one is the route this mod has been played on since 1.0.
inline bool WantOpenXR( const char* setting, const wchar_t* runtimeJson, LogFn log )
{
	const std::wstring active32 = ActiveRuntime( false );
	const std::wstring active64 = ActiveRuntime( true );
	log( "openxr: active runtime for 32-bit programs: %S",
		 active32.empty() ? L"(none registered)" : active32.c_str() );
	log( "openxr: active runtime for 64-bit programs: %S",
		 active64.empty() ? L"(none registered)" : active64.c_str() );

	if ( _stricmp( setting, "openxr" ) == 0 )
	{
		log( "openxr: vr_runtime = openxr" );
		return true;
	}
	if ( _stricmp( setting, "auto" ) == 0 )
	{
		std::wstring pick = ( runtimeJson && *runtimeJson ) ? runtimeJson : active32;
		for ( wchar_t& c : pick )
			c = (wchar_t)towlower( c );
		const bool steam = pick.find( L"steamxr" ) != std::wstring::npos;
		const bool use = !pick.empty() && !steam;
		log( "openxr: vr_runtime = auto -> %s (%s)", use ? "OpenXR" : "OpenVR",
			 pick.empty() ? "no 32-bit OpenXR runtime is registered"
			 : steam	  ? "the 32-bit runtime is SteamVR, which OpenVR reaches directly"
						  : "a 32-bit runtime other than SteamVR is registered" );
		return use;
	}
	if ( _stricmp( setting, "openvr" ) != 0 )
		log( "openxr: vr_runtime = '%s' is not openvr, openxr or auto -- using openvr", setting );
	return false;
}

inline bool LoadLoader( const wchar_t* dir, LogFn log )
{
	static HMODULE s_loader = nullptr;
	if ( s_loader )
		return true;
	const std::wstring path = std::wstring( dir ) + L"\\openxr_loader.dll";
	s_loader = LoadLibraryExW( path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH );
	if ( !s_loader )
		log( "openxr: could not load %S (error %lu)", path.c_str(), GetLastError() );
	return s_loader != nullptr;
}

// Point the loader at one runtime manifest. The environment variable is the
// usual way but the loader ignores it in an elevated process, and old games are
// often set to run as administrator; the loader property has no such rule.
inline void UseRuntimeManifest( const wchar_t* json, LogFn log )
{
	SetEnvironmentVariableW( L"XR_RUNTIME_JSON", json );

	char utf8[MAX_PATH * 3] = {};
	WideCharToMultiByte( CP_UTF8, 0, json, -1, utf8, sizeof( utf8 ) - 1, nullptr, nullptr );
	PFN_xrInitializeLoaderKHR init = nullptr;
	if ( XR_SUCCEEDED( xrGetInstanceProcAddr( XR_NULL_HANDLE, "xrInitializeLoaderKHR",
											  (PFN_xrVoidFunction*)&init ) ) &&
		 init )
	{
		const XrLoaderInitPropertyValueEXT value = { "XR_RUNTIME_JSON", utf8 };
		XrLoaderInitInfoPropertiesEXT info = { XR_TYPE_LOADER_INIT_INFO_PROPERTIES_EXT };
		info.propertyValueCount = 1;
		info.propertyValues = &value;
		const XrResult r = init( (const XrLoaderInitInfoBaseHeaderKHR*)&info );
		if ( XR_FAILED( r ) )
			log( "openxr: loader did not take the runtime manifest as a property (%d) -- "
				 "the environment variable still applies unless the game runs elevated",
				 (int)r );
	}
}

inline const char* ResultName( XrInstance instance, XrResult r )
{
	static char buffer[XR_MAX_RESULT_STRING_SIZE];
	if ( instance != XR_NULL_HANDLE && XR_SUCCEEDED( xrResultToString( instance, r, buffer ) ) )
		return buffer;
	switch ( r )
	{
	case XR_ERROR_RUNTIME_UNAVAILABLE:
		return "XR_ERROR_RUNTIME_UNAVAILABLE (no 32-bit OpenXR runtime is active)";
	case XR_ERROR_RUNTIME_FAILURE:
		return "XR_ERROR_RUNTIME_FAILURE";
	case XR_ERROR_INITIALIZATION_FAILED:
		return "XR_ERROR_INITIALIZATION_FAILED";
	case XR_ERROR_EXTENSION_NOT_PRESENT:
		return "XR_ERROR_EXTENSION_NOT_PRESENT";
	case XR_ERROR_API_VERSION_UNSUPPORTED:
		return "XR_ERROR_API_VERSION_UNSUPPORTED";
	default:
		break;
	}
	_snprintf_s( buffer, sizeof( buffer ), _TRUNCATE, "XrResult %d", (int)r );
	return buffer;
}

struct Instance
{
	XrInstance instance = XR_NULL_HANDLE;
	XrSystemId system = XR_NULL_SYSTEM_ID;
	bool hpController = false;    // XR_EXT_hp_mixed_reality_controller enabled
	char systemName[XR_MAX_SYSTEM_NAME_SIZE] = "";
	unsigned int width = 0;       // recommended, per eye
	unsigned int height = 0;
	char error[256] = "";
};

inline void Destroy( Instance& x )
{
	if ( x.instance != XR_NULL_HANDLE )
		xrDestroyInstance( x.instance );
	x.instance = XR_NULL_HANDLE;
	x.system = XR_NULL_SYSTEM_ID;
}

inline XrResult CreateInstanceOnce( Instance& x, LogFn log )
{
	uint32_t count = 0;
	XrResult r = xrEnumerateInstanceExtensionProperties( nullptr, 0, &count, nullptr );
	if ( XR_FAILED( r ) )
		return r;
	std::vector<XrExtensionProperties> exts( count, { XR_TYPE_EXTENSION_PROPERTIES } );
	r = xrEnumerateInstanceExtensionProperties( nullptr, count, &count, exts.data() );
	if ( XR_FAILED( r ) )
		return r;

	// By name, not through the platform header: that would need vulkan.h, and
	// the launcher has no other use for it.
	static const char* const kVulkan = "XR_KHR_vulkan_enable";
	bool vulkan = false;
	x.hpController = false;
	for ( const XrExtensionProperties& e : exts )
	{
		if ( strcmp( e.extensionName, kVulkan ) == 0 )
			vulkan = true;
		else if ( strcmp( e.extensionName,
						  XR_EXT_HP_MIXED_REALITY_CONTROLLER_EXTENSION_NAME ) == 0 )
			x.hpController = true;
	}
	log( "openxr: runtime offers %u extensions, %s %s, HP controller profile %s", count,
		 kVulkan, vulkan ? "yes" : "NO", x.hpController ? "yes" : "no" );
	if ( !vulkan )
		return XR_ERROR_EXTENSION_NOT_PRESENT;

	const char* enabled[2] = { kVulkan, XR_EXT_HP_MIXED_REALITY_CONTROLLER_EXTENSION_NAME };
	XrInstanceCreateInfo info = { XR_TYPE_INSTANCE_CREATE_INFO };
	strcpy_s( info.applicationInfo.applicationName, "SiN Episodes VR" );
	info.applicationInfo.applicationVersion = 1;
	strcpy_s( info.applicationInfo.engineName, "sinvr" );
	info.applicationInfo.apiVersion = XR_MAKE_VERSION( 1, 0, 0 );
	info.enabledExtensionCount = x.hpController ? 2 : 1;
	info.enabledExtensionNames = enabled;
	return xrCreateInstance( &info, &x.instance );
}

// Instance, system and recommended size. Everything is undone on failure, so
// the caller can go straight on to OpenVR.
inline bool Create( Instance& x, const wchar_t* runtimeJson, LogFn log )
{
	x.error[0] = 0;
	const bool forced = runtimeJson && *runtimeJson;
	if ( forced )
	{
		log( "openxr: runtime manifest from sinvr.cfg: %S", runtimeJson );
		UseRuntimeManifest( runtimeJson, log );
	}

	XrResult r = CreateInstanceOnce( x, log );
	if ( r == XR_ERROR_RUNTIME_UNAVAILABLE && !forced )
	{
		// Virtual Desktop ships a 32-bit runtime without registering it.
		// ProgramW6432, because ProgramFiles is the x86 folder in here.
		wchar_t programFiles[MAX_PATH] = {};
		if ( GetEnvironmentVariableW( L"ProgramW6432", programFiles, MAX_PATH ) )
		{
			const std::wstring vdxr = std::wstring( programFiles ) +
				L"\\Virtual Desktop Streamer\\OpenXR\\virtualdesktop-openxr-32.json";
			if ( FileExists( vdxr.c_str() ) )
			{
				log( "openxr: no active 32-bit runtime; trying Virtual Desktop's: %S",
					 vdxr.c_str() );
				UseRuntimeManifest( vdxr.c_str(), log );
				r = CreateInstanceOnce( x, log );
			}
		}
	}
	if ( XR_FAILED( r ) )
	{
		_snprintf_s( x.error, sizeof( x.error ), _TRUNCATE, "xrCreateInstance failed: %s",
					 ResultName( XR_NULL_HANDLE, r ) );
		x.instance = XR_NULL_HANDLE;
		return false;
	}

	XrInstanceProperties props = { XR_TYPE_INSTANCE_PROPERTIES };
	if ( XR_SUCCEEDED( xrGetInstanceProperties( x.instance, &props ) ) )
		log( "openxr: runtime is %s %u.%u.%u", props.runtimeName,
			 (unsigned)XR_VERSION_MAJOR( props.runtimeVersion ),
			 (unsigned)XR_VERSION_MINOR( props.runtimeVersion ),
			 (unsigned)XR_VERSION_PATCH( props.runtimeVersion ) );

	XrSystemGetInfo get = { XR_TYPE_SYSTEM_GET_INFO };
	get.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
	r = xrGetSystem( x.instance, &get, &x.system );
	if ( XR_FAILED( r ) )
	{
		_snprintf_s( x.error, sizeof( x.error ), _TRUNCATE, "xrGetSystem failed: %s%s",
					 ResultName( x.instance, r ),
					 r == XR_ERROR_FORM_FACTOR_UNAVAILABLE ? " (headset not connected?)" : "" );
		Destroy( x );
		return false;
	}

	XrSystemProperties system = { XR_TYPE_SYSTEM_PROPERTIES };
	if ( XR_SUCCEEDED( xrGetSystemProperties( x.instance, x.system, &system ) ) )
		strcpy_s( x.systemName, system.systemName );

	XrViewConfigurationView views[2] = { { XR_TYPE_VIEW_CONFIGURATION_VIEW },
										 { XR_TYPE_VIEW_CONFIGURATION_VIEW } };
	uint32_t viewCount = 0;
	if ( XR_SUCCEEDED( xrEnumerateViewConfigurationViews(
			 x.instance, x.system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &viewCount,
			 views ) ) &&
		 viewCount > 0 )
	{
		x.width = views[0].recommendedImageRectWidth;
		x.height = views[0].recommendedImageRectHeight;
	}
	log( "openxr: headset '%s', recommended %ux%u per eye", x.systemName, x.width, x.height );
	return true;
}

} // namespace xrboot
} // namespace sinvr
