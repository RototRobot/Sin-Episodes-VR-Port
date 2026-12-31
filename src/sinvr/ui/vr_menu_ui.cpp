// The VR settings menu's ImGui window. See vr_menu_ui.h.
#include "vr_menu_ui.h"

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

#include "imgui.h"
#include "imgui_impl_dx9.h"

#include "../../common/log.h"

namespace sinvr {

namespace {

// Help text for whatever the pointer is over, shown in the strip at the bottom
// rather than as a tooltip: a tooltip waits for the pointer to stop, and a
// laser held in a hand never quite does.
const char* g_hoverTip = nullptr;
const char* g_hoverLabel = nullptr;

void NoteHover( const MenuItem* it )
{
	if ( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenBlockedByActiveItem ) )
	{
		g_hoverTip = it->tip;
		g_hoverLabel = it->label;
	}
}

// "0.350" -> "0.35", "4.000" -> "4"
void FormatFloat( float v, char* out, size_t size )
{
	_snprintf_s( out, size, _TRUNCATE, "%.3f", v );
	char* dot = strchr( out, '.' );
	if ( !dot )
		return;
	char* end = out + strlen( out ) - 1;
	while ( end > dot && *end == '0' )
		*end-- = 0;
	if ( end == dot )
		*end = 0;
}

} // namespace

void VRMenuUI::SetItems( const MenuItem* items, int count )
{
	m_items = items;
	m_count = count;
}

bool VRMenuUI::EnsureDevice( IDirect3DDevice9* device )
{
	if ( !device )
		return false;

	if ( !m_context )
	{
		IMGUI_CHECKVERSION();
		ImGui::CreateContext();
		ImGuiIO& io = ImGui::GetIO();
		io.IniFilename = nullptr;   // nothing written into the game folder
		io.LogFilename = nullptr;
		io.MouseDrawCursor = true;  // the pointer's own cursor, on the panel
		io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
		io.BackendFlags &= ~ImGuiBackendFlags_HasMouseCursors;

		// Segoe UI if it is there; ImGui's own font if not.
		char font[MAX_PATH];
		const UINT n = GetWindowsDirectoryA( font, MAX_PATH );
		bool loaded = false;
		if ( n > 0 && n < MAX_PATH - 32 )
		{
			strcat_s( font, "\\Fonts\\segoeui.ttf" );
			if ( GetFileAttributesA( font ) != INVALID_FILE_ATTRIBUTES )
				loaded = io.Fonts->AddFontFromFileTTF( font, 22.0f ) != nullptr;
		}
		if ( !loaded )
			io.Fonts->AddFontDefault();
		// The HUD's numbers: bold and baked large, so they stay sharp.
		{
			char bold[MAX_PATH];
			const UINT nb = GetWindowsDirectoryA( bold, MAX_PATH );
			if ( nb > 0 && nb < MAX_PATH - 32 )
			{
				strcat_s( bold, "\\Fonts\\segoeuib.ttf" );
				if ( GetFileAttributesA( bold ) != INVALID_FILE_ATTRIBUTES )
					m_bigFont = io.Fonts->AddFontFromFileTTF( bold, 112.0f );
			}
		}

		ImGui::StyleColorsDark();
		ImGuiStyle& s = ImGui::GetStyle();
		s.WindowRounding = 6.0f;
		s.FrameRounding = 4.0f;
		s.GrabRounding = 4.0f;
		s.GrabMinSize = 22.0f;     // easy to catch with a laser
		s.ScrollbarSize = 22.0f;
		s.FramePadding = ImVec2( 8.0f, 6.0f );
		s.ItemSpacing = ImVec2( 10.0f, 8.0f );
		s.Colors[ImGuiCol_WindowBg].w = 1.0f;
		m_context = true;
		Log( "vr menu: ImGui %s context created (%s)", IMGUI_VERSION,
			 loaded ? "Segoe UI" : "default font" );
	}

	if ( m_device != device )
	{
		// A new device: everything made on the old one is gone.
		if ( m_backend )
		{
			ImGui_ImplDX9_Shutdown();
			m_backend = false;
		}
		if ( m_texture )
		{
			m_texture->Release();
			m_texture = nullptr;
		}
		if ( m_hudTexture )
		{
			m_hudTexture->Release();
			m_hudTexture = nullptr;
		}
		if ( m_magTexture )
		{
			m_magTexture->Release();
			m_magTexture = nullptr;
		}
		if ( m_wristTexture )
		{
			m_wristTexture->Release();
			m_wristTexture = nullptr;
		}
		if ( m_menuTexture )
		{
			m_menuTexture->Release();
			m_menuTexture = nullptr;
		}
		m_device = device;
	}

	if ( !m_backend )
	{
		if ( !ImGui_ImplDX9_Init( device ) )
		{
			++m_failures;
			return false;
		}
		m_backend = true;
	}

	if ( !m_texture )
	{
		if ( FAILED( device->CreateTexture( kSize, kSize, 1, D3DUSAGE_RENDERTARGET,
											 D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &m_texture,
											 nullptr ) ) ||
			 !m_texture )
		{
			m_texture = nullptr;
			++m_failures;
			LogWarn( "vr menu: could not create the %dx%d panel texture", kSize, kSize );
			return false;
		}
	}
	return true;
}

bool VRMenuUI::Frame( IDirect3DDevice9* device, const MenuInput& in, float dt, bool opening )
{
	if ( !EnsureDevice( device ) )
		return false;

	ImGui_ImplDX9_NewFrame();
	ImGuiIO& io = ImGui::GetIO();
	io.DisplaySize = ImVec2( (float)kSize, (float)kSize );
	io.DeltaTime = ( dt > 0.0f && dt < 0.5f ) ? dt : 1.0f / 90.0f;

	// The pointer. Off the panel reads as the mouse leaving the window.
	if ( in.pointerValid )
		io.AddMousePosEvent( in.u * kSize, in.v * kSize );
	else
		io.AddMousePosEvent( -FLT_MAX, -FLT_MAX );
	io.AddMouseButtonEvent( 0, in.pointerValid && in.click );
	if ( fabsf( in.scroll ) > 0.0f )
		io.AddMouseWheelEvent( 0.0f, in.scroll );

	ImGui::NewFrame();
	m_closeRequested = false;
	Build( opening );
	ImGui::Render();

	// Into the panel texture: no depth, cleared to transparent, so ImGui's
	// blending leaves premultiplied alpha behind.
	IDirect3DSurface9* target = nullptr;
	if ( FAILED( m_texture->GetSurfaceLevel( 0, &target ) ) || !target )
	{
		++m_failures;
		return false;
	}
	IDirect3DSurface9* oldTarget = nullptr;
	IDirect3DSurface9* oldDepth = nullptr;
	D3DVIEWPORT9 oldViewport;
	device->GetRenderTarget( 0, &oldTarget );
	device->GetDepthStencilSurface( &oldDepth );
	device->GetViewport( &oldViewport );

	bool ok = SUCCEEDED( device->SetRenderTarget( 0, target ) );
	if ( ok )
	{
		device->SetDepthStencilSurface( nullptr );
		D3DVIEWPORT9 vp = { 0, 0, kSize, kSize, 0.0f, 1.0f };
		device->SetViewport( &vp );
		device->Clear( 0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_ARGB( 0, 0, 0, 0 ), 1.0f, 0 );
		// With alpha writes left off by the engine the panel has no opacity, and is
		// added to the scene like light (as MenuColumn, below).
		DWORD oldMask = 0xF, oldSrgb = 0;
		device->GetRenderState( D3DRS_COLORWRITEENABLE, &oldMask );
		device->GetRenderState( D3DRS_SRGBWRITEENABLE, &oldSrgb );
		device->SetRenderState( D3DRS_COLORWRITEENABLE, 0xF );
		device->SetRenderState( D3DRS_SRGBWRITEENABLE, FALSE );
		ImGui_ImplDX9_RenderDrawData( ImGui::GetDrawData() );
		device->SetRenderState( D3DRS_COLORWRITEENABLE, oldMask );
		device->SetRenderState( D3DRS_SRGBWRITEENABLE, oldSrgb );
	}

	if ( oldTarget )
	{
		device->SetRenderTarget( 0, oldTarget );
		oldTarget->Release();
	}
	device->SetDepthStencilSurface( oldDepth );
	if ( oldDepth )
		oldDepth->Release();
	device->SetViewport( &oldViewport );
	target->Release();

	if ( ok )
		++m_frames;
	else
		++m_failures;
	return ok;
}

void VRMenuUI::Item( const MenuItem& it )
{
	ImGui::PushID( it.key );
	char text[64] = "";
	bool saveNow = false;

	switch ( it.type )
	{
	case kItemToggle:
	{
		bool v = it.get() >= 0.5f;
		if ( ImGui::Checkbox( it.label, &v ) )
		{
			if ( it.set )
				it.set( v ? 1.0f : 0.0f );
			strcpy_s( text, v ? "1" : "0" );
			saveNow = true;
		}
		NoteHover( &it );
		break;
	}
	case kItemSlider:
	{
		float v = it.get();
		if ( ImGui::SliderFloat( it.label, &v, it.lo, it.hi, it.fmt ? it.fmt : "%.2f",
								 ImGuiSliderFlags_AlwaysClamp ) &&
			 it.set )
			it.set( v );
		NoteHover( &it );
		// Live while dragging; written to the file once, when it is let go.
		if ( ImGui::IsItemDeactivatedAfterEdit() )
		{
			FormatFloat( it.get(), text, sizeof( text ) );
			saveNow = true;
		}
		break;
	}
	case kItemInt:
	{
		int v = (int)floorf( it.get() + 0.5f );
		if ( ImGui::SliderInt( it.label, &v, (int)it.lo, (int)it.hi, it.fmt ? it.fmt : "%d",
							   ImGuiSliderFlags_AlwaysClamp ) &&
			 it.set )
			it.set( (float)v );
		NoteHover( &it );
		if ( ImGui::IsItemDeactivatedAfterEdit() )
		{
			_snprintf_s( text, sizeof( text ), _TRUNCATE, "%d", (int)floorf( it.get() + 0.5f ) );
			saveNow = true;
		}
		break;
	}
	case kItemChoice:
	{
		int v = (int)floorf( it.get() + 0.5f );
		if ( v < 0 || v >= it.numChoices )
			v = 0;
		// Buttons rather than a dropdown: a combo's popup is a second, smaller
		// target for a laser, and these lists are short.
		ImGui::TextUnformatted( it.label );
		NoteHover( &it );
		for ( int c = 0; c < it.numChoices; ++c )
		{
			ImGui::SameLine();
			const bool on = ( c == v );
			if ( on )
				ImGui::PushStyleColor( ImGuiCol_Button, ImGui::GetStyleColorVec4( ImGuiCol_ButtonActive ) );
			const bool pressed = ImGui::Button( it.choices[c] );
			if ( const char* t = pressed && on && it.again ? it.again( c ) : nullptr )
			{
				strcpy_s( text, t );
				saveNow = true;
			}
			if ( pressed && !on )
			{
				v = c;
				if ( it.set )
					it.set( (float)c );
				if ( it.values )
					strcpy_s( text, it.values[c] );
				else
					_snprintf_s( text, sizeof( text ), _TRUNCATE, "%d", c );
				saveNow = true;
			}
			if ( on )
				ImGui::PopStyleColor();
			NoteHover( &it );
		}
		break;
	}
	}

	if ( it.restart )
	{
		ImGui::SameLine();
		ImGui::TextDisabled( "(restart)" );
		NoteHover( &it );
	}

	if ( saveNow && m_save )
		m_save( it, text );
	ImGui::PopID();
}

void VRMenuUI::Build( bool opening )
{
	g_hoverTip = nullptr;
	g_hoverLabel = nullptr;
	{
		float a = m_opacity ? *m_opacity : 1.0f;
		a = a < 0.3f ? 0.3f : ( a > 1.0f ? 1.0f : a );
		ImGui::GetStyle().Colors[ImGuiCol_WindowBg].w = a;
		ImGui::GetStyle().Colors[ImGuiCol_PopupBg].w = a;
	}

	ImGui::SetNextWindowPos( ImVec2( 0.0f, 0.0f ) );
	ImGui::SetNextWindowSize( ImVec2( (float)kSize, (float)kSize ) );
	m_open = true;
	if ( !ImGui::Begin( "SiN VR settings", &m_open,
						ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
							ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings ) )
	{
		ImGui::End();
		return;
	}
	if ( !m_open )
		m_closeRequested = true;

	ImGui::TextWrapped( "Changes apply at once and are saved. Point with the gun hand, "
						"trigger to click and drag; turn stick scrolls; move-stick click "
						"closes." );
	if ( ImGui::Button( "Recentre" ) && m_recenter )
		m_recenter();
	if ( opening )
		ImGui::SetItemDefaultFocus();
	if ( m_advanced )
	{
		ImGui::SameLine();
		const bool on = *m_advanced;
		if ( on )
			ImGui::PushStyleColor( ImGuiCol_Button, ImGui::GetStyleColorVec4( ImGuiCol_ButtonActive ) );
		if ( ImGui::Button( on ? "Advanced settings: on###adv" : "Advanced settings: off###adv" ) )
		{
			*m_advanced = !on;
			static const MenuItem kAdvanced = { "", nullptr, "Advanced settings",
												"vr_menu_advanced", kItemToggle };
			if ( m_save )
				m_save( kAdvanced, *m_advanced ? "1" : "0" );
		}
		if ( on )
			ImGui::PopStyleColor();
	}
	const bool adv = m_advanced && *m_advanced;

	// The help strip's height, reserved at the bottom.
	const float helpHeight = ImGui::GetTextLineHeightWithSpacing() * 3.2f;

	if ( ImGui::BeginTabBar( "##pages", ImGuiTabBarFlags_FittingPolicyResizeDown ) )
	{
		// Pages in the order they first appear in the table.
		const char* pages[16];
		int numPages = 0;
		for ( int i = 0; i < m_count && numPages < 16; ++i )
		{
			if ( m_items[i].advanced && !adv )
				continue;
			bool seen = false;
			for ( int p = 0; p < numPages; ++p )
				seen = seen || strcmp( pages[p], m_items[i].page ) == 0;
			if ( !seen )
				pages[numPages++] = m_items[i].page;
		}
		for ( int p = 0; p < numPages; ++p )
		{
			if ( !ImGui::BeginTabItem( pages[p] ) )
				continue;
			m_activePage = pages[p];
			ImGui::BeginChild( "##page", ImVec2( 0.0f, -helpHeight ), ImGuiChildFlags_NavFlattened );
			ImGui::PushItemWidth( ImGui::GetContentRegionAvail().x * 0.5f );
			const char* group = nullptr;
			bool shown = true;
			for ( int i = 0; i < m_count; ++i )
			{
				const MenuItem& it = m_items[i];
				if ( strcmp( it.page, pages[p] ) != 0 || ( it.advanced && !adv ) )
					continue;
				if ( it.group && ( !group || strcmp( group, it.group ) != 0 ) )
				{
					// Fine tuning, and the gamepad's, stay folded until wanted.
					bool fold = true;
					for ( int k = 0; k < m_count && fold; ++k )
						fold = m_items[k].advanced || strcmp( m_items[k].page, it.page ) != 0 ||
							   !m_items[k].group || strcmp( m_items[k].group, it.group ) != 0;
					fold = ( fold && strcmp( it.page, "Menu" ) != 0 ) || strcmp( it.group, "Gamepad" ) == 0;
					shown = true;
					if ( fold )
						shown = ImGui::CollapsingHeader( it.group );
					else
						ImGui::SeparatorText( it.group );
					group = it.group;
				}
				if ( shown )
					Item( it );
			}
			ImGui::PopItemWidth();
			ImGui::EndChild();
			ImGui::EndTabItem();
		}
		ImGui::EndTabBar();
	}

	// The help strip.
	ImGui::Separator();
	if ( g_hoverTip )
	{
		ImGui::TextColored( ImVec4( 1.0f, 0.85f, 0.3f, 1.0f ), "%s", g_hoverLabel );
		ImGui::TextWrapped( "%s", g_hoverTip );
	}
	else
		ImGui::TextDisabled( "Point at a setting to see what it does." );

	ImGui::End();
}

void VRMenuUI::DeviceLost()
{
	if ( m_backend )
		ImGui_ImplDX9_InvalidateDeviceObjects();
	if ( m_texture )
	{
		m_texture->Release();
		m_texture = nullptr;
	}
	if ( m_hudTexture )
	{
		m_hudTexture->Release();
		m_hudTexture = nullptr;
	}
	if ( m_magTexture )
	{
		m_magTexture->Release();
		m_magTexture = nullptr;
	}
	if ( m_wristTexture )
	{
		m_wristTexture->Release();
		m_wristTexture = nullptr;
	}
	if ( m_menuTexture )
	{
		m_menuTexture->Release();
		m_menuTexture = nullptr;
	}
	if ( m_hudCtx && m_hudBackend )
	{
		ImGuiContext* prev = ImGui::GetCurrentContext();
		ImGui::SetCurrentContext( (ImGuiContext*)m_hudCtx );
		ImGui_ImplDX9_InvalidateDeviceObjects();
		ImGui::SetCurrentContext( prev );
	}
}

// ---- THE GUN-HAND AMMO PANEL --------------------------------------------------
//
// One ImGui frame of its own, into a 512x256 texture: the magazine large, the
// carried rounds beside it, the alt ammo and five grenade dots underneath.
static ImFont* LoadHudFonts()
{
	ImGuiIO& io = ImGui::GetIO();
	io.IniFilename = nullptr;
	io.LogFilename = nullptr;
	io.Fonts->AddFontDefault();
	char bold[MAX_PATH];
	const UINT nb = GetWindowsDirectoryA( bold, MAX_PATH );
	if ( nb > 0 && nb < MAX_PATH - 32 )
	{
		strcat_s( bold, "\\Fonts\\segoeuib.ttf" );
		if ( GetFileAttributesA( bold ) != INVALID_FILE_ATTRIBUTES )
			return io.Fonts->AddFontFromFileTTF( bold, 112.0f );
	}
	return nullptr;
}

bool VRMenuUI::EnsureHud( IDirect3DDevice9* device )
{
	if ( !m_hudCtx )
	{
		ImGuiContext* prev = ImGui::GetCurrentContext();
		ImGuiContext* ctx = ImGui::CreateContext();
		ImGui::SetCurrentContext( ctx );
		m_hudBig = LoadHudFonts();
		if ( m_menuFontPath[0] )
		{
			wchar_t w[MAX_PATH] = {};
			MultiByteToWideChar( CP_UTF8, 0, m_menuFontPath, -1, w, MAX_PATH );
			if ( GetFileAttributesW( w ) != INVALID_FILE_ATTRIBUTES )
				m_menuFont = ImGui::GetIO().Fonts->AddFontFromFileTTF( m_menuFontPath, 72.0f );
		}
		ImGui::StyleColorsDark();
		ImGui::SetCurrentContext( prev );
		m_hudCtx = ctx;
		Log( "hud: ImGui context of its own created" );
	}
	ImGui::SetCurrentContext( (ImGuiContext*)m_hudCtx );
	if ( m_hudDevice != device )
	{
		if ( m_hudBackend )
		{
			ImGui_ImplDX9_Shutdown();
			m_hudBackend = false;
		}
		if ( m_hudTexture )
		{
			m_hudTexture->Release();
			m_hudTexture = nullptr;
		}
		if ( m_magTexture )
		{
			m_magTexture->Release();
			m_magTexture = nullptr;
		}
		if ( m_wristTexture )
		{
			m_wristTexture->Release();
			m_wristTexture = nullptr;
		}
		if ( m_menuTexture )
		{
			m_menuTexture->Release();
			m_menuTexture = nullptr;
		}
		m_hudDevice = device;
		FreeHudArt();
	}
	if ( !m_hudBackend )
	{
		if ( !ImGui_ImplDX9_Init( device ) )
		{
			++m_failures;
			return false;
		}
		m_hudBackend = true;
	}
	if ( m_artDevice != device )
		LoadHudArt( device );
	return true;
}

void VRMenuUI::SetHudArtDir( const wchar_t* dir )
{
	wcsncpy_s( m_artDir, dir ? dir : L"", _TRUNCATE );
}

void VRMenuUI::FreeHudArt()
{
	for ( int i = 0; i < kArtCount; ++i )
		if ( m_art[i] )
		{
			m_art[i]->Release();
			m_art[i] = nullptr;
		}
	m_artDevice = nullptr;
	m_artLoaded = 0;
}

// One raw texture: "SVH1", width, height, then B,G,R,A rows. Managed pool, so
// a device reset keeps it.
static IDirect3DTexture9* LoadRgba( IDirect3DDevice9* device, const wchar_t* path )
{
	HANDLE f = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr );
	if ( f == INVALID_HANDLE_VALUE )
		return nullptr;
	IDirect3DTexture9* tex = nullptr;
	DWORD got = 0;
	unsigned int head[3] = {};
	if ( ReadFile( f, head, sizeof( head ), &got, nullptr ) && got == sizeof( head ) &&
		 head[0] == 0x31485653 /* SVH1 */ && head[1] > 0 && head[1] <= 2048 && head[2] > 0 &&
		 head[2] <= 2048 &&
		 SUCCEEDED( device->CreateTexture( head[1], head[2], 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED,
										   &tex, nullptr ) ) )
	{
		D3DLOCKED_RECT lr;
		bool ok = false;
		if ( SUCCEEDED( tex->LockRect( 0, &lr, nullptr, 0 ) ) )
		{
			ok = true;
			const DWORD row = head[1] * 4;
			for ( unsigned int y = 0; y < head[2] && ok; ++y )
				ok = ReadFile( f, (unsigned char*)lr.pBits + y * lr.Pitch, row, &got, nullptr ) &&
					 got == row;
			tex->UnlockRect( 0 );
		}
		if ( !ok )
		{
			tex->Release();
			tex = nullptr;
		}
	}
	CloseHandle( f );
	return tex;
}

void VRMenuUI::LoadHudArt( IDirect3DDevice9* device )
{
	FreeHudArt();
	m_artDevice = device;
	static const wchar_t* names[kArtCount] = { L"wrist_chassis",	L"health_liquid", L"ammo_box_sockets",
												L"ammo_box",		 L"grenade_on",	L"grenade_off",
												L"bullet" };
	for ( int i = 0; i < kArtCount; ++i )
	{
		wchar_t path[MAX_PATH];
		_snwprintf_s( path, MAX_PATH, _TRUNCATE, L"%s\\%s.rgba", m_artDir, names[i] );
		m_art[i] = m_artDir[0] ? LoadRgba( device, path ) : nullptr;
		m_artLoaded += m_art[i] ? 1 : 0;
	}
	Log( "hud: art %d of %d texture(s) loaded from %ls%s", m_artLoaded, (int)kArtCount,
		 m_artDir[0] ? m_artDir : L"(no folder set)",
		 m_artLoaded < kArtCount ? " -- missing ones are drawn as plain boxes" : "" );
}

// One ImGui frame of its own, into `tex` (made on first use): Begin a window
// covering it, the caller draws, then EndInto renders it.
static void BeginPanel( int w, int h )
{
	ImGui_ImplDX9_NewFrame();
	ImGuiIO& io = ImGui::GetIO();
	io.DisplaySize = ImVec2( (float)w, (float)h );
	io.DeltaTime = 1.0f / 90.0f;
	io.AddMousePosEvent( -FLT_MAX, -FLT_MAX );
	io.AddMouseButtonEvent( 0, false );
	ImGui::NewFrame();
	ImGui::SetNextWindowPos( ImVec2( 0, 0 ) );
	ImGui::SetNextWindowSize( ImVec2( (float)w, (float)h ) );
	ImGui::SetNextWindowBgAlpha( 0.0f );
	ImGui::Begin( "##hudpanel", nullptr,
				  ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
					  ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings );
}

bool VRMenuUI::RenderInto( IDirect3DDevice9* device, IDirect3DTexture9*& tex, int w, int h )
{
	ImGui::End();
	ImGui::Render();
	if ( !tex )
	{
		if ( FAILED( device->CreateTexture( w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8,
											 D3DPOOL_DEFAULT, &tex, nullptr ) ) ||
			 !tex )
		{
			tex = nullptr;
			++m_failures;
			return false;
		}
	}
	IDirect3DSurface9* target = nullptr;
	if ( FAILED( tex->GetSurfaceLevel( 0, &target ) ) || !target )
		return false;
	IDirect3DSurface9* oldTarget = nullptr;
	IDirect3DSurface9* oldDepth = nullptr;
	D3DVIEWPORT9 oldViewport;
	device->GetRenderTarget( 0, &oldTarget );
	device->GetDepthStencilSurface( &oldDepth );
	device->GetViewport( &oldViewport );
	bool ok = SUCCEEDED( device->SetRenderTarget( 0, target ) );
	if ( ok )
	{
		device->SetDepthStencilSurface( nullptr );
		D3DVIEWPORT9 vp = { 0, 0, (DWORD)w, (DWORD)h, 0.0f, 1.0f };
		device->SetViewport( &vp );
		device->Clear( 0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_ARGB( 0, 0, 0, 0 ), 1.0f, 0 );
		ImGui_ImplDX9_RenderDrawData( ImGui::GetDrawData() );
	}
	if ( oldTarget )
	{
		device->SetRenderTarget( 0, oldTarget );
		oldTarget->Release();
	}
	device->SetDepthStencilSurface( oldDepth );
	if ( oldDepth )
		oldDepth->Release();
	device->SetViewport( &oldViewport );
	target->Release();
	return ok;
}

// ---- HUD ART HELPERS ----------------------------------------------------------

static ImTextureID Tex( IDirect3DTexture9* t ) { return (ImTextureID)(intptr_t)t; }

// Text with a soft glow: the glow colour drawn round it, then the text.
static void GlowText( ImDrawList* dl, ImFont* font, float px, ImVec2 at, ImU32 col, ImU32 glow,
					  const char* t )
{
	static const float o[8][2] = { { -3, 0 }, { 3, 0 }, { 0, -3 }, { 0, 3 },
								   { -2, -2 }, { 2, -2 }, { -2, 2 }, { 2, 2 } };
	for ( int i = 0; i < 8; ++i )
		dl->AddText( font, px, ImVec2( at.x + o[i][0], at.y + o[i][1] ), glow, t );
	dl->AddText( font, px, ImVec2( at.x + 2, at.y + 3 ), IM_COL32( 0, 0, 0, 160 ), t );
	dl->AddText( font, px, at, col, t );
}

// A segmented bar, `f` of it lit, in the box's bottom slot.
static void SegmentBar( ImDrawList* dl, ImVec2 a, ImVec2 b, float f, ImU32 on, ImU32 off )
{
	const int n = 12;
	const float gap = 4.0f;
	const float w = ( b.x - a.x - gap * ( n + 1 ) ) / n;
	const int lit = (int)( f * n + 0.5f );
	for ( int i = 0; i < n; ++i )
	{
		const float x = a.x + gap + i * ( w + gap );
		dl->AddRectFilled( ImVec2( x, a.y + 3 ), ImVec2( x + w, b.y - 3 ), i < lit ? on : off, 2.0f );
	}
}

// ---- THE GUN-HAND AMMO PANEL --------------------------------------------------
//
// 512x472, the user's ammo box: magazine count big, carried after it, the
// secondary round below, the magazine as a lit bar in the bottom slot, and --
// when grenades are not on the belt -- the box with five grenade sockets.
bool VRMenuUI::HudFrame( IDirect3DDevice9* device, const HudAmmoView& v )
{
	ImGuiContext* prev = ImGui::GetCurrentContext();
	if ( !EnsureHud( device ) )
	{
		ImGui::SetCurrentContext( prev );
		return false;
	}
	BeginPanel( kHudW, kHudH );
	ImDrawList* dl = ImGui::GetForegroundDrawList();
	ImFont* big = m_hudBig ? (ImFont*)m_hudBig : ImGui::GetFont();
	const float W = (float)kHudW, H = (float)kHudH;

	const bool sockets = v.grenades >= 0;
	IDirect3DTexture9* box = m_art[sockets ? kArtAmmoBoxSockets : kArtAmmoBox];
	// The screen and the bottom slot, as fractions of the art.
	const float sx0 = sockets ? 0.117f : 0.109f, sx1 = sockets ? 0.895f : 0.891f;
	const float sy0 = sockets ? 0.120f : 0.122f, sy1 = sockets ? 0.771f : 0.806f;
	const float bx0 = sockets ? 0.103f : 0.109f, bx1 = sockets ? 0.895f : 0.891f;
	const float by0 = sockets ? 0.816f : 0.850f, by1 = sockets ? 0.883f : 0.887f;
	if ( box )
		dl->AddImage( Tex( box ), ImVec2( 0, 0 ), ImVec2( W, H ) );
	else
	{
		dl->AddRectFilled( ImVec2( 6, 6 ), ImVec2( W - 6, H - 6 ), IM_COL32( 14, 26, 40, 225 ), 20.0f );
		dl->AddRect( ImVec2( 6, 6 ), ImVec2( W - 6, H - 6 ), IM_COL32( 110, 130, 150, 255 ), 20.0f, 0, 8.0f );
	}

	// The user's layout: the secondary round and its count centred on top, the
	// magazine / carried large and centred below, shrunk to fit the screen.
	const ImU32 text = IM_COL32( 235, 246, 255, 255 );
	const ImU32 altCol = IM_COL32( 140, 205, 255, 255 );
	const ImU32 glow = IM_COL32( 40, 150, 255, 55 );
	const ImU32 amber = IM_COL32( 255, 175, 60, 255 );
	const float scrL = W * sx0 + 14.0f, scrR = W * sx1 - 14.0f;
	const float scrT = H * sy0, scrB = H * sy1;
	const float scrCx = ( scrL + scrR ) * 0.5f;
	const bool haveAlt = v.alt >= 0, haveMain = v.clip >= 0;
	char t[32], u[32];
	if ( haveAlt )
	{
		const float px = 132.0f;
		_snprintf_s( t, sizeof( t ), _TRUNCATE, "%d", v.alt );
		const ImVec2 sz = big->CalcTextSizeA( px, FLT_MAX, 0.0f, t );
		const float iconH = px * 0.62f, iconW = iconH * 27.0f / 69.0f, gap = 24.0f;
		const float rowW = iconW + gap + sz.x;
		const float cy = haveMain ? scrT + ( scrB - scrT ) * 0.27f : ( scrT + scrB ) * 0.5f;
		const float x = scrCx - rowW * 0.5f;
		IDirect3DTexture9* bullet = m_art[kArtBullet];
		if ( bullet )
			dl->AddImage( Tex( bullet ), ImVec2( x, cy - iconH * 0.5f ), ImVec2( x + iconW, cy + iconH * 0.5f ) );
		else
			dl->AddCircleFilled( ImVec2( x + iconW * 0.5f, cy ), iconW * 0.5f, amber, 24 );
		GlowText( dl, big, px, ImVec2( x + iconW + gap, cy - sz.y * 0.5f ), altCol, glow, t );
	}
	if ( haveMain )
	{
		float px = 176.0f, pxR = 150.0f;
		_snprintf_s( t, sizeof( t ), _TRUNCATE, "%d", v.clip );
		if ( v.reserve >= 0 )
			_snprintf_s( u, sizeof( u ), _TRUNCATE, "/%d", v.reserve );
		else
			u[0] = 0;
		ImVec2 a = big->CalcTextSizeA( px, FLT_MAX, 0.0f, t );
		ImVec2 b = big->CalcTextSizeA( pxR, FLT_MAX, 0.0f, u );
		const float room = scrR - scrL;
		if ( a.x + b.x > room )
		{
			const float k = room / ( a.x + b.x );
			px *= k;
			pxR *= k;
			a = big->CalcTextSizeA( px, FLT_MAX, 0.0f, t );
			b = big->CalcTextSizeA( pxR, FLT_MAX, 0.0f, u );
		}
		const float cy = haveAlt ? scrT + ( scrB - scrT ) * 0.68f : ( scrT + scrB ) * 0.5f;
		const float x = scrCx - ( a.x + b.x ) * 0.5f;
		const ImU32 col = v.clip == 0 ? amber : text;
		GlowText( dl, big, px, ImVec2( x, cy - a.y * 0.5f ), col,
				  v.clip == 0 ? IM_COL32( 255, 140, 40, 55 ) : glow, t );
		if ( u[0] )
			// Bottoms lined up with the bigger number.
			GlowText( dl, big, pxR, ImVec2( x + a.x, cy - a.y * 0.5f + ( a.y - b.y ) * 0.82f ),
					  IM_COL32( 205, 228, 248, 255 ), glow, u );
	}
	if ( v.clip >= 0 && v.clipMax > 0 )
	{
		float f = (float)v.clip / (float)v.clipMax;
		f = f < 0.0f ? 0.0f : ( f > 1.0f ? 1.0f : f );
		SegmentBar( dl, ImVec2( W * bx0 + 10.0f, H * by0 ), ImVec2( W * bx1 - 12.0f, H * by1 ), f,
					IM_COL32( 255, 205, 40, 255 ), IM_COL32( 60, 55, 30, 200 ) );
	}
	if ( sockets )
	{
		static const float sy[5] = { 0.2695f, 0.3743f, 0.4760f, 0.5808f, 0.6826f };
		const float r = 0.0386f * W * 1.25f;
		const int n = v.grenades > 5 ? 5 : v.grenades;
		IDirect3DTexture9* on = m_art[kArtGrenadeOn];
		for ( int i = 0; i < n; ++i )
		{
			const ImVec2 c( 0.0647f * W, sy[i] * H );
			if ( on )
				dl->AddImage( Tex( on ), ImVec2( c.x - r, c.y - r ), ImVec2( c.x + r, c.y + r ) );
			else
				dl->AddCircleFilled( c, r * 0.7f, IM_COL32( 255, 205, 40, 255 ), 24 );
		}
	}
	const bool ok = RenderInto( device, m_hudTexture, kHudW, kHudH );
	ImGui::SetCurrentContext( prev );
	return ok;
}

// ---- THE MAGAZINE LABEL -------------------------------------------------------
//
// 256x236: the plain ammo box, the rounds in the held magazine in the middle and
// as a lit bar in the bottom slot.
bool VRMenuUI::MagLabelFrame( IDirect3DDevice9* device, int count, int full )
{
	ImGuiContext* prev = ImGui::GetCurrentContext();
	if ( !EnsureHud( device ) )
	{
		ImGui::SetCurrentContext( prev );
		return false;
	}
	BeginPanel( kMagW, kMagH );
	ImDrawList* dl = ImGui::GetForegroundDrawList();
	ImFont* big = m_hudBig ? (ImFont*)m_hudBig : ImGui::GetFont();
	const float W = (float)kMagW, H = (float)kMagH;
	if ( m_art[kArtAmmoBox] )
		dl->AddImage( Tex( m_art[kArtAmmoBox] ), ImVec2( 0, 0 ), ImVec2( W, H ) );
	else
	{
		dl->AddRectFilled( ImVec2( 4, 4 ), ImVec2( W - 4, H - 4 ), IM_COL32( 14, 26, 40, 225 ), 14.0f );
		dl->AddRect( ImVec2( 4, 4 ), ImVec2( W - 4, H - 4 ), IM_COL32( 110, 130, 150, 255 ), 14.0f, 0, 5.0f );
	}
	char t[16];
	_snprintf_s( t, sizeof( t ), _TRUNCATE, "%d", count );
	const float px = 108.0f;
	const ImVec2 sz = big->CalcTextSizeA( px, FLT_MAX, 0.0f, t );
	const float cx = W * 0.5f, cy = H * ( 0.122f + 0.806f ) * 0.5f;
	GlowText( dl, big, px, ImVec2( cx - sz.x * 0.5f, cy - sz.y * 0.5f ),
			  count == 0 ? IM_COL32( 255, 175, 60, 255 ) : IM_COL32( 170, 225, 255, 255 ),
			  count == 0 ? IM_COL32( 255, 140, 40, 45 ) : IM_COL32( 40, 150, 255, 45 ), t );
	if ( full > 0 )
	{
		float f = (float)count / (float)full;
		f = f < 0.0f ? 0.0f : ( f > 1.0f ? 1.0f : f );
		SegmentBar( dl, ImVec2( W * 0.109f + 5.0f, H * 0.850f ), ImVec2( W * 0.891f - 6.0f, H * 0.887f ),
					f, IM_COL32( 255, 205, 40, 255 ), IM_COL32( 60, 55, 30, 200 ) );
	}
	const bool ok = RenderInto( device, m_magTexture, kMagW, kMagH );
	ImGui::SetCurrentContext( prev );
	return ok;
}

// ---- THE OFF-WRIST PANEL -----------------------------------------------------
//
// 512x398, the user's vitals chassis: red liquid behind the glass at the health
// level, the number over it (Immersive), air in the left tube and mutagen in
// the right.
bool VRMenuUI::WristFrame( IDirect3DDevice9* device, const HudWristView& v )
{
	ImGuiContext* prev = ImGui::GetCurrentContext();
	if ( !EnsureHud( device ) )
	{
		ImGui::SetCurrentContext( prev );
		return false;
	}
	BeginPanel( kWristW, kWristH );
	ImDrawList* dl = ImGui::GetForegroundDrawList();
	ImFont* big = m_hudBig ? (ImFont*)m_hudBig : ImGui::GetFont();
	const float W = (float)kWristW, H = (float)kWristH;
	const ImVec2 c( 0.5f * W, 0.4916f * H );
	const float r = 0.2798f * W;

	// Behind the glass: dark, then the liquid up to the level.
	dl->AddCircleFilled( c, r, IM_COL32( 8, 10, 16, 200 ), 64 );
	if ( v.health > 0 )
	{
		float f = v.health / 100.0f;
		f = f > 1.0f ? 1.0f : f;
		const float levelY = c.y + r - 2.0f * r * f;
		IDirect3DTexture9* liquid = m_art[kArtHealthLiquid];
		const float lr = r * 1.04f;
		if ( liquid )
		{
			const float v0 = ( levelY - ( c.y - lr ) ) / ( 2.0f * lr );
			dl->AddImage( Tex( liquid ), ImVec2( c.x - lr, levelY ), ImVec2( c.x + lr, c.y + lr ),
						  ImVec2( 0.0f, v0 < 0.0f ? 0.0f : v0 ), ImVec2( 1.0f, 1.0f ) );
		}
		else if ( f > 0.995f )
			dl->AddCircleFilled( c, r, IM_COL32( 205, 30, 30, 230 ), 64 );
		else
		{
			const float a = asinf( 1.0f - 2.0f * f );
			dl->PathArcTo( c, r, a, 3.14159265f - a, 48 );
			dl->PathFillConvex( IM_COL32( 205, 30, 30, 230 ) );
		}
		if ( f < 0.995f )
		{
			const float dy = levelY - c.y;
			const float hx = sqrtf( r * r - dy * dy > 0.0f ? r * r - dy * dy : 0.0f ) * 0.96f;
			dl->AddLine( ImVec2( c.x - hx, levelY ), ImVec2( c.x + hx, levelY ),
						 IM_COL32( 255, 150, 130, 170 ), 3.0f );
		}
	}

	// The tubes: air left, mutagen right, filling from the bottom.
	struct Tube
	{
		float x0, x1, value;
		ImU32 top, bottom;
	};
	const Tube tubes[2] = {
		{ 0.0565f, 0.1239f, v.air, IM_COL32( 120, 210, 255, 235 ), IM_COL32( 20, 110, 230, 235 ) },
		{ 0.8717f, 0.9435f, v.mutagen, IM_COL32( 170, 255, 120, 235 ), IM_COL32( 40, 170, 40, 235 ) } };
	const float ty0 = 0.1872f * H, ty1 = 0.7682f * H;

	IDirect3DTexture9* chassis = m_art[kArtWristChassis];
	if ( chassis )
		dl->AddImage( Tex( chassis ), ImVec2( 0, 0 ), ImVec2( W, H ) );
	else
	{
		dl->AddCircle( c, r, IM_COL32( 140, 155, 175, 255 ), 64, 14.0f );
		for ( int i = 0; i < 2; ++i )
			dl->AddRect( ImVec2( tubes[i].x0 * W - 4, ty0 - 4 ), ImVec2( tubes[i].x1 * W + 4, ty1 + 4 ),
						 IM_COL32( 140, 155, 175, 255 ), 6.0f, 0, 5.0f );
	}
	for ( int i = 0; i < 2; ++i )
	{
		if ( tubes[i].value <= 0.0f )
			continue;
		const float f = tubes[i].value > 1.0f ? 1.0f : tubes[i].value;
		const float x0 = tubes[i].x0 * W + 4.0f, x1 = tubes[i].x1 * W - 4.0f;
		const float y = ty1 - ( ty1 - ty0 ) * f;
		dl->AddRectFilledMultiColor( ImVec2( x0, y ), ImVec2( x1, ty1 - 3.0f ), tubes[i].top, tubes[i].top,
									 tubes[i].bottom, tubes[i].bottom );
		dl->AddLine( ImVec2( x0, y ), ImVec2( x1, y ), IM_COL32( 255, 255, 255, 150 ), 2.0f );
	}

	if ( v.health >= 0 && v.healthNumber )
	{
		char t[16];
		_snprintf_s( t, sizeof( t ), _TRUNCATE, "%d", v.health );
		const float px = v.health >= 100 ? 104.0f : 122.0f;
		const ImVec2 sz = big->CalcTextSizeA( px, FLT_MAX, 0.0f, t );
		GlowText( dl, big, px, ImVec2( c.x - sz.x * 0.5f, c.y - sz.y * 0.5f ),
				  v.health <= 25 ? IM_COL32( 255, 120, 90, 255 ) : IM_COL32( 255, 205, 50, 255 ),
				  IM_COL32( 255, 150, 20, 50 ), t );
	}

	const bool ok = RenderInto( device, m_wristTexture, kWristW, kWristH );
	ImGui::SetCurrentContext( prev );
	return ok;
}

// ---- THE MENU COLUMN ----------------------------------------------------------

void VRMenuUI::SetMenuFont( const wchar_t* path )
{
	WideCharToMultiByte( CP_UTF8, 0, path ? path : L"", -1, m_menuFontPath, sizeof( m_menuFontPath ),
						 nullptr, nullptr );
}

// A box with its corners cut, as a path.
static void CutBox( ImDrawList* dl, ImVec2 a, ImVec2 b, float c )
{
	dl->PathLineTo( ImVec2( a.x + c, a.y ) );
	dl->PathLineTo( ImVec2( b.x - c, a.y ) );
	dl->PathLineTo( ImVec2( b.x, a.y + c ) );
	dl->PathLineTo( ImVec2( b.x, b.y - c ) );
	dl->PathLineTo( ImVec2( b.x - c, b.y ) );
	dl->PathLineTo( ImVec2( a.x + c, b.y ) );
	dl->PathLineTo( ImVec2( a.x, b.y - c ) );
	dl->PathLineTo( ImVec2( a.x, a.y + c ) );
}

// Brackets at both ends of a box, `reach` along its top and bottom.
static void Brackets( ImDrawList* dl, ImVec2 a, ImVec2 b, float c, float reach, ImU32 col, float w )
{
	for ( int s = 0; s < 2; ++s )
	{
		const float x = s ? b.x : a.x, d = s ? -1.0f : 1.0f;
		dl->PathLineTo( ImVec2( x + d * reach, a.y ) );
		dl->PathLineTo( ImVec2( x + d * c, a.y ) );
		dl->PathLineTo( ImVec2( x, a.y + c ) );
		dl->PathLineTo( ImVec2( x, b.y - c ) );
		dl->PathLineTo( ImVec2( x + d * c, b.y ) );
		dl->PathLineTo( ImVec2( x + d * reach, b.y ) );
		dl->PathStroke( col, 0, w );
	}
}

static void GlassPlate( ImDrawList* dl, ImVec2 a, ImVec2 b, float c, ImU32 fill, ImU32 sheen, ImU32 edge )
{
	CutBox( dl, a, b, c );
	dl->PathFillConvex( fill );
	// Lighter towards the top, as if lit from above.
	const float mid = a.y + ( b.y - a.y ) * 0.55f;
	dl->AddRectFilledMultiColor( ImVec2( a.x + c, a.y + 3 ), ImVec2( b.x - c, mid ), sheen, sheen,
								 sheen & 0x00FFFFFF, sheen & 0x00FFFFFF );
	CutBox( dl, a, b, c );
	dl->PathStroke( edge, ImDrawFlags_Closed, 2.0f );
}

bool VRMenuUI::MenuButtonsFrame( IDirect3DDevice9* device, const MenuButtonsView& v )
{
	ImGuiContext* prev = ImGui::GetCurrentContext();
	if ( !EnsureHud( device ) )
	{
		ImGui::SetCurrentContext( prev );
		return false;
	}
	BeginPanel( kMenuW, kMenuH );
	ImDrawList* dl = ImGui::GetForegroundDrawList();
	ImFont* font = m_menuFont ? (ImFont*)m_menuFont : m_hudBig ? (ImFont*)m_hudBig : ImGui::GetFont();
	const float W = (float)kMenuW;

	// The logo, standing free; only EMERGENCE has a plate behind it.
	if ( v.logo )
	{
		for ( int k = 3; k >= 0; --k )   // stacked sheets, the lower ones fainter
		{
			const float d = k * 11.0f, in = k * 9.0f;
			const ImVec2 q[4] = { ImVec2( 104 + in, 300 + d ), ImVec2( W - 104 - in, 300 + d ),
								  ImVec2( W - 146 - in, 392 + d ), ImVec2( 146 + in, 392 + d ) };
			dl->AddConvexPolyFilled( q, 4, k ? IM_COL32( 12, 74, 94, 80 ) : IM_COL32( 10, 78, 100, 215 ) );
			dl->AddPolyline( q, 4, IM_COL32( 96, 214, 240, k ? 110 - k * 24 : 230 ), ImDrawFlags_Closed,
							 k ? 2.0f : 3.5f );
		}
		for ( float y = 312.0f; y < 388.0f; y += 12.0f )
		{
			const float in = ( y - 300.0f ) * 42.0f / 92.0f + 6.0f;
			dl->AddLine( ImVec2( 104 + in, y ), ImVec2( W - 104 - in, y ), IM_COL32( 96, 214, 240, 40 ), 2.0f );
		}
		// A piece of the sheet, placed by its own coordinates (1024 x 512).
		const auto Piece = [&]( float u0, float v0, float u1, float v1, float x, float y, ImU32 tint ) {
			const float s = 0.98f, ox = ( W - 1024.0f * s ) * 0.5f;
			dl->AddImage( Tex( v.logo ), ImVec2( ox + u0 * 1024 * s + x, v0 * 512 * s + y ),
						  ImVec2( ox + u1 * 1024 * s + x, v1 * 512 * s + y ), ImVec2( u0, v0 ),
						  ImVec2( u1, v1 ), tint );
		};
		// The brush strokes get thickness, back to front; EPISODES sits
		// between them and is too fine for it.
		const float lift = -26.0f;
		for ( int k = 12; k > 0; --k )
		{
			const int c = 78 - k * 4;
			const ImU32 side = IM_COL32( c, c, c, 255 );
			Piece( 0.0f, 0.09f, 1.0f, 0.518f, k * 0.8f, lift + k, side );
			Piece( 0.0f, 0.518f, 0.515f, 0.60f, k * 0.8f, lift + k, side );
			Piece( 0.885f, 0.518f, 1.0f, 0.56f, k * 0.8f, lift + k, side );
		}
		for ( int k = 3; k > 0; --k )
			Piece( 0.515f, 0.518f, 0.885f, 0.60f, k * 0.8f, lift + k, IM_COL32( 40, 40, 40, 255 ) );
		Piece( 0.0f, 0.09f, 1.0f, 0.60f, 0.0f, lift, IM_COL32_WHITE );
		Piece( 0.0f, 0.63f, 1.0f, 0.78f, 0.0f, 346.0f - 0.70f * 512 * 0.98f, IM_COL32_WHITE );
	}
	else
	{
		const char* t = "SIN EPISODES";
		const ImVec2 sz = font->CalcTextSizeA( 110.0f, FLT_MAX, 0.0f, t );
		GlowText( dl, font, 110.0f, ImVec2( ( W - sz.x ) * 0.5f, 222 - sz.y * 0.5f ),
				  IM_COL32( 255, 170, 40, 255 ), IM_COL32( 255, 90, 20, 60 ), t );
	}

	for ( int i = 0; i < v.count; ++i )
	{
		float y0, y1;
		MenuButtonRow( v.count, i, y0, y1 );
		const bool hot = i == v.hover;
		const ImVec2 a( (float)kMenuButtonX, y0 ), b( W - kMenuButtonX, y1 );
		if ( hot )
		{
			const int g = 150 + (int)( 60.0f * v.pulse );
			GlassPlate( dl, a, b, 20.0f, IM_COL32( 22, 128, 158, g ), IM_COL32( 170, 245, 255, 110 ),
						IM_COL32( 170, 245, 255, 255 ) );
			for ( int k = 3; k > 0; --k )   // a soft halo round it
				Brackets( dl, ImVec2( a.x - 34, a.y - 8 ), ImVec2( b.x + 34, b.y + 8 ), 24.0f, 74.0f,
						  IM_COL32( 90, 220, 255, 26 ), 5.0f + k * 7.0f );
			Brackets( dl, ImVec2( a.x - 34, a.y - 8 ), ImVec2( b.x + 34, b.y + 8 ), 24.0f, 74.0f,
					  IM_COL32( 160, 243, 255, 255 ), 6.0f );
		}
		else
			GlassPlate( dl, a, b, 20.0f, IM_COL32( 14, 84, 108, 185 ), IM_COL32( 90, 205, 235, 60 ),
						IM_COL32( 60, 160, 190, 130 ) );
		Brackets( dl, a, b, 20.0f, 54.0f, hot ? IM_COL32( 215, 252, 255, 255 ) : IM_COL32( 96, 214, 240, 230 ),
				  hot ? 5.0f : 4.0f );

		const char* t = v.label[i] ? v.label[i] : "";
		const float px = 72.0f;
		const ImVec2 sz = font->CalcTextSizeA( px, FLT_MAX, 0.0f, t );
		GlowText( dl, font, px, ImVec2( ( W - sz.x ) * 0.5f, ( y0 + y1 - sz.y ) * 0.5f ),
				  hot ? IM_COL32( 255, 255, 255, 255 ) : IM_COL32( 176, 240, 252, 255 ),
				  hot ? IM_COL32( 120, 235, 255, 70 ) : IM_COL32( 20, 130, 165, 40 ), t );
	}

	if ( v.footer && v.count > 0 )
	{
		float y0, y1;
		MenuButtonRow( v.count, v.count - 1, y0, y1 );
		const float px = 34.0f;
		const ImVec2 sz = font->CalcTextSizeA( px, FLT_MAX, 0.0f, v.footer );
		dl->AddText( font, px, ImVec2( ( W - sz.x ) * 0.5f, y1 + 44.0f ), IM_COL32( 255, 255, 255, 255 ),
					 v.footer );
	}

	// The engine leaves alpha writes off here, and ImGui does not set them: the
	// texture then has no opacity and the whole column is added to the scene,
	// washed out and see-through.
	DWORD oldMask = 0xF, oldSrgb = 0;
	device->GetRenderState( D3DRS_COLORWRITEENABLE, &oldMask );
	device->GetRenderState( D3DRS_SRGBWRITEENABLE, &oldSrgb );
	device->SetRenderState( D3DRS_COLORWRITEENABLE, 0xF );
	device->SetRenderState( D3DRS_SRGBWRITEENABLE, FALSE );
	const bool ok = RenderInto( device, m_menuTexture, kMenuW, kMenuH );
	device->SetRenderState( D3DRS_COLORWRITEENABLE, oldMask );
	device->SetRenderState( D3DRS_SRGBWRITEENABLE, oldSrgb );
	ImGui::SetCurrentContext( prev );
	return ok;
}

void VRMenuUI::Shutdown()
{
	DeviceLost();
	FreeHudArt();
	if ( m_hudCtx )
	{
		ImGuiContext* prev = ImGui::GetCurrentContext();
		ImGui::SetCurrentContext( (ImGuiContext*)m_hudCtx );
		if ( m_hudBackend )
			ImGui_ImplDX9_Shutdown();
		m_hudBackend = false;
		ImGui::DestroyContext( (ImGuiContext*)m_hudCtx );
		ImGui::SetCurrentContext( prev == (ImGuiContext*)m_hudCtx ? nullptr : prev );
		m_hudCtx = nullptr;
		m_hudDevice = nullptr;
	}
	if ( m_backend )
	{
		ImGui_ImplDX9_Shutdown();
		m_backend = false;
	}
	if ( m_context )
	{
		ImGui::DestroyContext();
		m_context = false;
	}
	m_device = nullptr;
}

} // namespace sinvr
