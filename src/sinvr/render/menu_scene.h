// The main menu and the pause menu, rebuilt for a headset.
//
// ---- WHAT THE GAME HAS -----------------------------------------------------------
//
// The main menu is a real map (maps/background01..06): a character, and a dozen
// flat planes of "equations", a logo and black bars, arranged for ONE flat camera
// 28 units from the character. In a headset that is a giant beside a stack of
// cardboard. The entries are a VGUI list (GameUI's CGameMenu) laid out across the
// whole screen, so on the mod's panel they end up far apart and off to one side.
//
// ---- WHAT THIS DOES --------------------------------------------------------------
//
//   * stands the player back from the character: the engine's own view origin is
//     moved (CViewSetup, before anything reads it), so culling, collision and the
//     eyes all agree. The character is the game's, untouched, life size.
//   * hides the map's planes (DrawProbe::SetMenuScene) and draws its own room
//     BEFORE the engine draws the eye: a 200 degree wall carrying the same art,
//     a floor, and a platform under the character's feet. The engine does not
//     clear colour, and does clear depth, so what is drawn first is simply the
//     background; the character lands on top of it.
//   * hides the VGUI list and draws a curved column of buttons, one for each
//     entry the game is showing, and runs the game's own command for it
//     (CBasePanel::RunMenuCommand). So Resume / Save / Arena come and go exactly
//     as the game decides, and hovering still makes the character react.
//   * in a pause menu: the same column, straight ahead, over a dimmed level.
//
// The dialogs (new game, load, options) are still the game's own, on the mod's
// flat panel. While one is open the buttons step aside.
//
// Nothing of the game's is shipped: the art and the font are read from the
// player's install. If GameUI or vgui2 is not the build this was read from, the
// buttons stay off and the game's list shows as before.
#pragma once

#include <windows.h>
#include <d3d9.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <vector>
#include "stereo.h"
#include "d3d9_present_hook.h"
#include "draw_probe.h"
#include "viewmodel.h"
#include "../ui/vr_menu_ui.h"
#include "../vr/vr_backend.h"
#include "../vr_camera.h"
#include "../sdk/source_interfaces.h"
#include "../../common/log.h"
#include "../../common/config.h"

namespace sinvr {

struct MenuSceneSettings
{
	bool enabled = true;
	float characterDistance = 105.0f;   // units from the player to the character
	float eyeHeight = 64.0f;            // units, the eyes above the menu's floor
	float buttonDistance = 80.0f;       // units to the column of buttons
	float pauseDim = 0.55f;             // 0..1, how far a paused level is darkened
	// The hand's tilt, the same as the game menu pointer's.
	float aimPitch = 58.0f;
	float aimYaw = 0.0f;
	bool useOffHand = false;
};

class MenuScene
{
public:
	void SetSettings( const MenuSceneSettings& s ) { m_settings = s; }
	void SetUI( VRMenuUI* ui ) { m_ui = ui; }
	void SetVersion( const char* version ) { m_version = version; }

	// ---- ONCE A FRAME, FIRST ----------------------------------------------------
	//
	// Before anything reads the view origin. `level` is the loaded map, or null.
	void BeginFrame( const char* level, bool background, VRCamera& camera )
	{
		++m_frame;
		m_main = m_settings.enabled && background && level;
		Probe().SetMenuScene( m_main );
		if ( !m_main )
			return;

		// Where each background map stands its character (their entity lists).
		static const float feet[6][3] = { { 51, -299, -962 }, { 48, -302, -962 }, { 48, -302, -962 },
										  { 46, -304, -963 }, { 46, -304, -959 }, { 46, -304, -959 } };
		const char* bg = strstr( level, "background" );
		int n = 1;
		if ( bg && bg[10] == '0' && bg[11] >= '1' && bg[11] <= '6' )
			n = bg[11] - '1';
		m_character = { feet[n][0], feet[n][1], feet[n][2] };
		m_floor = m_character.z - PadHeight();

		// Along the line the map's own camera looked down, so the character
		// still faces the player; only further back.
		const float a = kCharacterFacing * kRad;
		m_centre = { m_character.x + cosf( a ) * m_settings.characterDistance,
					 m_character.y + sinf( a ) * m_settings.characterDistance,
					 m_floor + m_settings.eyeHeight };
		m_yaw = NormalizeAngle( kCharacterFacing + 180.0f - kCharacterLeft );

		CViewSetup* vs = const_cast<CViewSetup*>( Stereo().ViewSetup() );
		if ( vs && Stereo().OwnsViewSetup() )
		{
			vs->origin = m_centre;
			vs->m_vUnreflectedOrigin = m_centre;
		}
		// Forward, wherever the player recentred, is the middle of the room.
		const float off = NormalizeAngle( m_yaw - camera.BodyYaw() );
		if ( fabsf( off ) > 0.01f )
			camera.AddBodyYaw( off );
	}

	bool MainMenu() const { return m_main; }

	// The engine's own answer to "is the main or pause menu up", or false when
	// it cannot be asked. IEngineVGui slot 13 in this build: its GameUI panel
	// exists and is visible.
	static bool EngineMenuShowing()
	{
		static bool s_tried = false;
		static void* s_vgui = nullptr;
		if ( !s_tried )
		{
			const HMODULE engine = GetModuleHandleA( "engine.dll" );
			using CreateFn = void*( __cdecl* )( const char*, int* );
			const CreateFn create = engine ? (CreateFn)GetProcAddress( engine, "CreateInterface" ) : nullptr;
			if ( !create )
				return false;
			s_tried = true;
			void* p = create( "VEngineVGui001", nullptr );
			static const unsigned char code[] = { 0x83, 0x79, 0x30, 0x00, 0x74, 0x12, 0x8b, 0x49, 0x30,
												  0x8b, 0x01, 0xff, 0x50, 0x7c, 0x84, 0xc0 };
			if ( p && VTableOf( p )[13] == (void*)( (uintptr_t)engine + 0x17dbb0 ) &&
				 SafeEqual( VTableOf( p )[13], code, sizeof( code ) ) )
				s_vgui = p;
			Log( "menu scene: the engine %s say whether its menu is showing",
				 s_vgui ? "can" : "CANNOT (another build), so the stick still ends a menu;" );
		}
		return s_vgui && VCall<13, bool>( s_vgui );
	}
	float MainYaw() const { return m_yaw; }

	// ---- WHILE A MENU IS UP, AFTER THE CAMERA -----------------------------------
	//
	// `head` is the eye point, `base` the view origin the hands are measured from.
	// True: the buttons have the pointer, and the game's own must stay parked.
	bool MenuFrame( IVRBackend& vr, const VRCamera& camera, const Vector& head, const Vector& base,
					bool reopened )
	{
		const bool held = vr.Input().attack;
		const bool pressed = held && !m_wasHeld && m_menuUp;
		m_wasHeld = held;
		if ( reopened )   // not every blink of the cursor between two screens
			m_placePause = true;
		m_menuUp = true;
		m_clicked = false;
		m_hoverChanged = false;

		if ( !m_settings.enabled || !m_ui )
			return m_live = false;
		// The backend really running, which may not be the one asked for.
		_snprintf_s( m_footer, _TRUNCATE, "SiN VR %s   %s", m_version, vr.Name() );

		// Painted during the last frame's eye passes.
		m_dialog = m_dialogSeen;
		m_dialogSeen = false;

		m_recentre = camera.RecentreCount();
		if ( !m_main && ( m_placePause || m_recentre != m_placedRecentre ) )
		{
			m_centre = head;
			m_yaw = camera.ViewAngles().y;
			m_floor = head.z - m_settings.eyeHeight;
			m_placedRecentre = m_recentre;
		}
		m_placePause = false;

		m_hideList = Bind() && ReadItems();
		m_live = m_hideList && !m_dialog;
		if ( !m_live )
		{
			m_hover = m_step = -1;
			m_laser = false;
			// A press that opened a dialog must not also click inside it.
			if ( !held )
				m_waitRelease = false;
			return m_waitRelease;
		}
		m_waitRelease = held;

		Point( vr, camera, base );
		if ( pressed && m_hover >= 0 )
		{
			const Entry* e = m_items[m_hover];
			m_clicked = true;
			++m_clicks;
			Log( "menu scene: %s -> %s", e->caption, e->command );
			RunCommand( e->command );
		}
		return true;
	}
	bool Clicked() const { return m_clicked; }
	bool HoverChanged() const { return m_hoverChanged; }

	void MenuClosed()
	{
		m_menuUp = false;
		m_live = m_hideList = false;
		m_laser = false;
		m_hover = m_step = -1;
		m_dialogSeen = false;
		m_uiPending = false;
	}

	// ---- VGUI, AS IT PAINTS ------------------------------------------------------
	//
	// From the PaintTraverse detour, for every panel. True: do not paint it.
	bool OnPanelPaint( unsigned int vpanel )
	{
		if ( !m_menuUp || !m_settings.enabled )
			return false;
		// Under the game's menu, over the level and its HUD. Not at the first
		// panel of the eye: something else can paint one before the level is
		// drawn, and the level then covered the backdrop in some directions.
		if ( m_uiPending && ( !m_bound || vpanel == m_basePanel ) )
		{
			m_uiPending = false;
			if ( !m_main )
			{
				DrawPauseBackdrop( m_eye );
				++m_backdrops;
			}
		}
		// The game dims the screen with a black sheet, which in VR is a dark
		// rectangle hanging in the level. Its opacity, read as it is painted.
		if ( m_bound && vpanel == m_basePanel )
			*reinterpret_cast<float*>( (char*)m_base + 0x13c ) = 0.0f;
		if ( !m_bound )
			return false;
		if ( vpanel == m_menuPanel )
			return m_hideList;
		const char* name = PanelName( vpanel );
		if ( name && !strncmp( name, "GameMenuButton", 14 ) )
			return m_hideList;
		if ( !m_dialogSeen && IsDialog( vpanel, name ) )
			m_dialogSeen = true;
		return false;
	}

	// ---- THE EYE PASSES ----------------------------------------------------------

	// Before the engine draws this eye.
	void PreEye( int eye )
	{
		m_eye = eye;
		m_uiPending = m_menuUp;
		if ( !m_main )
			return;
		Pass p;
		if ( !p.Begin( eye, true ) )
		{
			++m_failed;
			return;
		}
		LoadArt( p.device );
		const float t = Seconds();
		BuildRoom();
		p.Blend( D3DBLEND_ONE, D3DBLEND_ZERO, false );
		p.Draw( m_floorTris );
		p.Draw( m_wall );
		p.Blend( D3DBLEND_SRCALPHA, D3DBLEND_ONE, true );
		Equations( p, kWallRadius, m_floor + 24.0f, 152.0f, 100.0f, 0.62f, t );
		p.Additive();
		p.Draw( m_lines );
		Platform( p, t );
		p.End();
		++m_rooms;
	}

	// After everything, before the eye is captured.
	void PostEye( int eye )
	{
		if ( !m_live || !m_ui )
			return;
		IDirect3DDevice9* device = D3D9Device();
		if ( !device )
			return;
		LoadArt( device );
		if ( eye == 0 || !m_ui->MenuButtonsTexture() )
		{
			MenuButtonsView v;
			v.count = m_count;
			for ( int i = 0; i < m_count; ++i )
				v.label[i] = m_items[i]->caption;
			v.hover = m_hover;
			v.pulse = 0.5f + 0.5f * sinf( Seconds() * 3.2f );
			v.logo = m_logo;
			if ( m_main )
				v.footer = m_footer;
			m_panelOk = m_ui->MenuButtonsFrame( device, v );
		}
		if ( !m_panelOk )
			return;

		Pass p;
		if ( !p.Begin( eye, false ) )
		{
			++m_failed;
			return;
		}
		// The column: a slice of a cylinder round the player.
		m_tris.clear();
		const float top = PanelTop(), h = PanelHeight();
		const float mid = PanelYaw(), half = PanelSpan() * 0.5f;
		const int kSeg = 20;
		for ( int i = 0; i < kSeg; ++i )
		{
			const float u0 = (float)i / kSeg, u1 = (float)( i + 1 ) / kSeg;
			const Vector a = Ring( m_settings.buttonDistance, mid + half - 2 * half * u0, top );
			const Vector b = Ring( m_settings.buttonDistance, mid + half - 2 * half * u1, top );
			Quad( m_tris, { a.x, a.y, a.z }, { b.x, b.y, b.z }, { a.x, a.y, a.z - h },
				  { b.x, b.y, b.z - h }, 0xFFFFFFFF, 0xFFFFFFFF, u0, 0.0f, u1, 1.0f );
		}
		p.Blend( D3DBLEND_ONE, D3DBLEND_INVSRCALPHA, false );
		p.Texture( m_ui->MenuButtonsTexture(), false );
		p.Draw( m_tris );
		p.Texture( nullptr, false );
		DrawLaser( p );
		p.End();
		++m_columns;
	}

	void LogState() const
	{
		if ( !m_settings.enabled )
		{
			Log( "menu scene: OFF (menu_modern = 0) -- the game's own menu" );
			return;
		}
		Log( "menu scene: %s | %s | buttons %s, %d entr%s, %u click(s), dialog %s | %u room(s), "
			 "%u backdrop(s), %u column(s) drawn, %u refused | art: equations %d of 7, border %s, logo %s, "
			 "platform %s",
			 m_main ? "MAIN MENU" : ( m_menuUp ? "PAUSE / other menu" : "no menu" ),
			 m_refused ? "GameUI REFUSED (another build)" : ( m_bound ? "GameUI bound" : "not bound yet" ),
			 m_live ? "LIVE" : "off", m_count, m_count == 1 ? "y" : "ies", m_clicks,
			 m_dialog ? "open" : "none", m_rooms, m_backdrops, m_columns, m_failed, m_equationsLoaded,
			 m_border ? "yes" : "NO", m_logo ? "yes" : "NO",
			 m_mesh.empty() ? "NO (sinvr_menu missing)" : ( m_platformTex ? "yes" : "no texture" ) );
	}

private:
	static constexpr float kRad = 0.01745329252f;
	static constexpr float kCharacterFacing = 64.0f;   // from the character to the player
	static constexpr float kCharacterLeft = 24.0f;     // degrees left of straight ahead
	static constexpr float kButtonsRight = 15.0f;      // degrees right of it
	static constexpr float kPlatformSize = 66.0f;      // units across
	static constexpr float kWallRadius = 230.0f;
	static constexpr float kWallHeight = 190.0f;
	static constexpr float kColumnWidth = 39.0f;       // units

	// The pad's surface above the floor: the platform's own thickness, less the
	// rim that stands above the pad.
	static float PadHeight() { return ( 0.054f + 0.030f ) * kPlatformSize; }

	struct V
	{
		float x, y, z;
		D3DCOLOR c;
		float u, v;
	};
	typedef std::vector<V> Tris;

	struct Entry
	{
		const char* name;      // the game's label, which is also the item panel's name
		const char* caption;
		const char* command;   // as in resource/GameMenu.res
		const char* event;     // "buttonname" in gameui_highlighted, or null
	};

	// ---- ONE BATCH OF FIXED-FUNCTION DRAWING -------------------------------------
	//
	// World-space triangles through the eye's own projection. The device belongs
	// to the engine: a state block and the render target are put back in End.
	struct Pass
	{
		IDirect3DDevice9* device = nullptr;
		IDirect3DSurface9* backBuffer = nullptr;
		IDirect3DSurface9* savedTarget = nullptr;
		IDirect3DStateBlock9* saved = nullptr;
		D3DVIEWPORT9 savedViewport = {};
		bool rebound = false;
		bool depth = false;

		bool Begin( int eye, bool wantDepth )
		{
			device = D3D9Device();
			const CViewSetup* vs = Stereo().OwnsViewSetup() ? Stereo().ViewSetup() : nullptr;
			unsigned int w = 0, h = 0;
			Stereo().BackbufferSize( w, h );
			float proj[4][4];
			if ( !device || !vs || !w || !h || !Stereo().EyeProjection( eye, 1.0f, 2000.0f, proj ) )
				return false;
			if ( FAILED( device->GetBackBuffer( 0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer ) ) || !backBuffer )
				return false;
			device->GetRenderTarget( 0, &savedTarget );
			device->GetViewport( &savedViewport );
			if ( FAILED( device->CreateStateBlock( D3DSBT_ALL, &saved ) ) || !saved )
			{
				saved = nullptr;
				End();
				return false;
			}
			if ( savedTarget != backBuffer )
			{
				if ( FAILED( device->SetRenderTarget( 0, backBuffer ) ) )
				{
					End();
					return false;
				}
				rebound = true;
			}
			D3DVIEWPORT9 full = { 0, 0, w, h, 0.0f, 1.0f };
			device->SetViewport( &full );

			device->SetVertexShader( nullptr );
			device->SetPixelShader( nullptr );
			device->SetFVF( D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1 );
			static const DWORD states[][2] = {
				{ D3DRS_ZENABLE, D3DZB_FALSE }, { D3DRS_ZWRITEENABLE, FALSE },
				{ D3DRS_ZFUNC, D3DCMP_LESSEQUAL }, { D3DRS_STENCILENABLE, FALSE },
				{ D3DRS_ALPHATESTENABLE, FALSE }, { D3DRS_ALPHABLENDENABLE, TRUE },
				{ D3DRS_SEPARATEALPHABLENDENABLE, FALSE }, { D3DRS_BLENDOP, D3DBLENDOP_ADD },
				{ D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_LIGHTING, FALSE },
				{ D3DRS_FOGENABLE, FALSE }, { D3DRS_SCISSORTESTENABLE, FALSE },
				{ D3DRS_CLIPPLANEENABLE, 0 }, { D3DRS_CLIPPING, TRUE },
				{ D3DRS_COLORWRITEENABLE, 0x7 }, { D3DRS_SRGBWRITEENABLE, FALSE },
				{ D3DRS_FILLMODE, D3DFILL_SOLID }, { D3DRS_SHADEMODE, D3DSHADE_GOURAUD },
				{ D3DRS_VERTEXBLEND, D3DVBF_DISABLE }, { D3DRS_SPECULARENABLE, FALSE },
				{ D3DRS_WRAP0, 0 }, { D3DRS_DEPTHBIAS, 0 }, { D3DRS_SLOPESCALEDEPTHBIAS, 0 },
			};
			for ( const auto& s : states )
				device->SetRenderState( (D3DRENDERSTATETYPE)s[0], s[1] );
			device->SetTextureStageState( 0, D3DTSS_TEXCOORDINDEX, 0 );
			device->SetTextureStageState( 0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE );
			device->SetTextureStageState( 0, D3DTSS_COLORARG1, D3DTA_TEXTURE );
			device->SetTextureStageState( 0, D3DTSS_COLORARG2, D3DTA_DIFFUSE );
			device->SetTextureStageState( 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE );
			device->SetTextureStageState( 0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE );
			device->SetTextureStageState( 1, D3DTSS_COLOROP, D3DTOP_DISABLE );
			device->SetTextureStageState( 1, D3DTSS_ALPHAOP, D3DTOP_DISABLE );
			device->SetSamplerState( 0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR );
			device->SetSamplerState( 0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR );
			device->SetSamplerState( 0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR );
			device->SetSamplerState( 0, D3DSAMP_MIPMAPLODBIAS, 0 );
			device->SetSamplerState( 0, D3DSAMP_MAXMIPLEVEL, 0 );
			device->SetSamplerState( 0, D3DSAMP_SRGBTEXTURE, FALSE );
			Texture( nullptr, false );

			// clip = projection x view, column vectors; D3D wants the transpose.
			Vector f, r, u;
			AnglesToBasis( vs->angles, f, r, u );
			const Vector o = Stereo().LifeEye( vs->origin );
			const float view[4][4] = {
				{ r.x, r.y, r.z, -( r.x * o.x + r.y * o.y + r.z * o.z ) },
				{ u.x, u.y, u.z, -( u.x * o.x + u.y * o.y + u.z * o.z ) },
				{ -f.x, -f.y, -f.z, f.x * o.x + f.y * o.y + f.z * o.z },
				{ 0, 0, 0, 1 },
			};
			D3DMATRIX m, identity = {};
			for ( int i = 0; i < 4; ++i )
			{
				identity.m[i][i] = 1.0f;
				for ( int j = 0; j < 4; ++j )
				{
					float s = 0.0f;
					for ( int k = 0; k < 4; ++k )
						s += proj[i][k] * view[k][j];
					m.m[j][i] = s;
				}
			}
			device->SetTransform( D3DTS_WORLD, &identity );
			device->SetTransform( D3DTS_VIEW, &identity );
			device->SetTransform( D3DTS_PROJECTION, &m );

			if ( wantDepth )
			{
				IDirect3DSurface9* ds = nullptr;
				if ( SUCCEEDED( device->GetDepthStencilSurface( &ds ) ) && ds )
				{
					depth = SUCCEEDED( device->Clear( 0, nullptr, D3DCLEAR_ZBUFFER, 0, 1.0f, 0 ) );
					ds->Release();
				}
			}
			return true;
		}
		void Depth( bool test, bool write )
		{
			device->SetRenderState( D3DRS_ZENABLE, depth && test ? D3DZB_TRUE : D3DZB_FALSE );
			device->SetRenderState( D3DRS_ZWRITEENABLE, depth && write );
		}
		// `maskOnly`: colour from the vertices, the texture gives only alpha.
		void Blend( D3DBLEND src, D3DBLEND dst, bool maskOnly )
		{
			device->SetRenderState( D3DRS_SRCBLEND, src );
			device->SetRenderState( D3DRS_DESTBLEND, dst );
			mask = maskOnly;
		}
		void Additive() { Texture( nullptr, false ); Blend( D3DBLEND_ONE, D3DBLEND_ONE, false ); }
		void Texture( IDirect3DTexture9* t, bool wrap )
		{
			device->SetTexture( 0, t );
			device->SetTextureStageState( 0, D3DTSS_COLOROP,
										  !t || mask ? D3DTOP_SELECTARG2 : D3DTOP_MODULATE );
			device->SetTextureStageState( 0, D3DTSS_ALPHAOP, t ? D3DTOP_MODULATE : D3DTOP_SELECTARG2 );
			device->SetSamplerState( 0, D3DSAMP_ADDRESSU, wrap ? D3DTADDRESS_WRAP : D3DTADDRESS_CLAMP );
			device->SetSamplerState( 0, D3DSAMP_ADDRESSV, wrap ? D3DTADDRESS_WRAP : D3DTADDRESS_CLAMP );
		}
		void Draw( const Tris& t )
		{
			const UINT n = (UINT)( t.size() / 3 );
			if ( !n )
				return;
			if ( g_originalDrawPrimUP )
				g_originalDrawPrimUP( device, D3DPT_TRIANGLELIST, n, t.data(), sizeof( V ) );
			else
				device->DrawPrimitiveUP( D3DPT_TRIANGLELIST, n, t.data(), sizeof( V ) );
		}
		void End()
		{
			// The platform's depth must not reach the engine's scene.
			if ( depth )
				device->Clear( 0, nullptr, D3DCLEAR_ZBUFFER, 0, 1.0f, 0 );
			if ( saved )
			{
				saved->Apply();
				saved->Release();
			}
			if ( rebound )
				device->SetRenderTarget( 0, savedTarget );
			if ( savedTarget )
				savedTarget->Release();
			if ( backBuffer )
				backBuffer->Release();
			if ( savedViewport.Width )
				device->SetViewport( &savedViewport );
		}
		bool mask = false;
	};

	static float Seconds()
	{
		static const DWORD start = GetTickCount();
		return ( GetTickCount() - start ) * 0.001f;
	}
	static D3DCOLOR Rgb( float r, float g, float b, float k, float a = 1.0f )
	{
		const auto c = []( float v ) { return (DWORD)( v < 0 ? 0 : v > 255 ? 255 : v ); };
		return D3DCOLOR_ARGB( c( a * 255.0f ), c( r * k ), c( g * k ), c( b * k ) );
	}
	static float Smooth( float x ) { x = x < 0 ? 0 : x > 1 ? 1 : x; return x * x * ( 3 - 2 * x ); }

	Vector Ring( float radius, float yaw, float z ) const
	{
		return { m_centre.x + cosf( yaw * kRad ) * radius, m_centre.y + sinf( yaw * kRad ) * radius, z };
	}
	// a b    top colours on a b, bottom on c d
	// c d
	static void Quad( Tris& t, const Vector& a, const Vector& b, const Vector& c, const Vector& d,
					  D3DCOLOR top, D3DCOLOR bottom, float u0 = 0, float v0 = 0, float u1 = 0, float v1 = 0 )
	{
		Quad4( t, a, b, c, d, top, top, bottom, bottom, u0, v0, u1, v1 );
	}
	static void Quad4( Tris& t, const Vector& a, const Vector& b, const Vector& c, const Vector& d,
					   D3DCOLOR ca, D3DCOLOR cb, D3DCOLOR cc, D3DCOLOR cd, float u0 = 0, float v0 = 0,
					   float u1 = 0, float v1 = 0 )
	{
		const V A = { a.x, a.y, a.z, ca, u0, v0 }, B = { b.x, b.y, b.z, cb, u1, v0 };
		const V C = { c.x, c.y, c.z, cc, u0, v1 }, D = { d.x, d.y, d.z, cd, u1, v1 };
		const V q[6] = { A, B, C, C, B, D };
		t.insert( t.end(), q, q + 6 );
	}

	// ---- THE ROOM ----------------------------------------------------------------

	// How far the wall reaches to each side, and how it fades out there.
	static constexpr float kWallHalf = 100.0f;
	static float WallFade( float off, float half ) { return Smooth( ( half - fabsf( off ) ) / 22.0f ); }

	// A horizontal band round the wall, with a soft glow above and below.
	void Band( Tris& t, float radius, float half, float z, float thick, float glow, float r, float g,
			   float b, float k ) const
	{
		const int seg = 60;
		for ( int i = 0; i < seg; ++i )
		{
			const float o0 = -half + 2 * half * i / seg, o1 = -half + 2 * half * ( i + 1 ) / seg;
			const float f0 = WallFade( o0, half ) * k, f1 = WallFade( o1, half ) * k;
			const auto P = [&]( float o, float dz ) { return Ring( radius, m_yaw - o, z + dz ); };
			const D3DCOLOR c0 = Rgb( r, g, b, f0 ), c1 = Rgb( r, g, b, f1 );
			const D3DCOLOR g0 = Rgb( r, g, b, f0 * 0.28f ), g1 = Rgb( r, g, b, f1 * 0.28f );
			Quad4( t, P( o0, thick ), P( o1, thick ), P( o0, -thick ), P( o1, -thick ), c0, c1, c0, c1 );
			Quad4( t, P( o0, glow ), P( o1, glow ), P( o0, 0 ), P( o1, 0 ), 0, 0, g0, g1 );
			Quad4( t, P( o0, 0 ), P( o1, 0 ), P( o0, -glow ), P( o1, -glow ), g0, g1, 0, 0 );
		}
	}

	// A line on the floor from a to b, faded by its distance from the player.
	void FloorLine( Tris& t, float ax, float ay, float bx, float by, float wide, float r, float g,
					float b, float k ) const
	{
		float dx = bx - ax, dy = by - ay;
		const float l = sqrtf( dx * dx + dy * dy );
		if ( l < 0.01f )
			return;
		const float nx = -dy / l * wide, ny = dx / l * wide, z = m_floor + 0.05f;
		const auto C = [&]( float x, float y ) {
			const float d = sqrtf( ( x - m_centre.x ) * ( x - m_centre.x ) + ( y - m_centre.y ) * ( y - m_centre.y ) );
			return Rgb( r, g, b, k * Smooth( ( kWallRadius - d ) / 70.0f ) );
		};
		const D3DCOLOR ca = C( ax, ay ), cb = C( bx, by );
		Quad4( t, { ax + nx, ay + ny, z }, { bx + nx, by + ny, z }, { ax - nx, ay - ny, z },
			   { bx - nx, by - ny, z }, ca, cb, ca, cb );
	}

	// Built once for each background map: nothing here moves.
	void BuildRoom()
	{
		if ( !m_wall.empty() && m_builtFor.x == m_centre.x && m_builtFor.y == m_centre.y &&
			 m_builtFor.z == m_centre.z )
			return;
		m_builtFor = m_centre;
		m_wall.clear();
		m_floorTris.clear();
		m_lines.clear();

		// The wall's own colour: dark at the edges, teal through the middle.
		const float rows[5][4] = { { 0.0f, 3, 20, 30 }, { 0.12f, 6, 42, 58 }, { 0.5f, 10, 62, 82 },
								   { 0.88f, 6, 40, 56 }, { 1.0f, 2, 12, 19 } };
		const int seg = 60;
		for ( int i = 0; i < seg; ++i )
			for ( int j = 0; j < 4; ++j )
			{
				const float o0 = -kWallHalf + 2 * kWallHalf * i / seg;
				const float o1 = -kWallHalf + 2 * kWallHalf * ( i + 1 ) / seg;
				const float f0 = WallFade( o0, kWallHalf ), f1 = WallFade( o1, kWallHalf );
				const float *lo = rows[j], *hi = rows[j + 1];
				const auto P = [&]( float o, float h ) {
					return Ring( kWallRadius + 2.0f, m_yaw - o, m_floor + h * kWallHeight );
				};
				Quad4( m_wall, P( o0, hi[0] ), P( o1, hi[0] ), P( o0, lo[0] ), P( o1, lo[0] ),
					   Rgb( hi[1], hi[2], hi[3], f0 ), Rgb( hi[1], hi[2], hi[3], f1 ),
					   Rgb( lo[1], lo[2], lo[3], f0 ), Rgb( lo[1], lo[2], lo[3], f1 ) );
			}

		// The floor, picking up a little of the wall in front of it.
		const float rings[5] = { 0.0f, 60.0f, 130.0f, 190.0f, kWallRadius + 2.0f };
		const int fseg = 72;
		for ( int i = 0; i < fseg; ++i )
			for ( int j = 0; j < 4; ++j )
			{
				const float y0 = 360.0f * i / fseg, y1 = 360.0f * ( i + 1 ) / fseg;
				const auto P = [&]( float y, float r ) { return Ring( r, m_yaw + y, m_floor ); };
				const auto C = [&]( float y, float r ) {
					const float o = y > 180.0f ? 360.0f - y : y;
					const float e = r / kWallRadius;
					const float k = ( 0.35f + 1.5f * e * e * e ) * Smooth( ( 130.0f - o ) / 70.0f ) + 0.12f;
					return Rgb( 5, 24, 34, k );
				};
				Quad4( m_floorTris, P( y0, rings[j + 1] ), P( y1, rings[j + 1] ), P( y0, rings[j] ),
					   P( y1, rings[j] ), C( y0, rings[j + 1] ), C( y1, rings[j + 1] ),
					   C( y0, rings[j] ), C( y1, rings[j] ) );
			}

		// Tiles, squared to the player.
		const float fx = cosf( m_yaw * kRad ), fy = sinf( m_yaw * kRad );
		const float step = 26.0f;
		for ( int i = -8; i <= 8; ++i )
			for ( int j = -8; j < 8; ++j )
			{
				const float a = i * step, b0 = j * step, b1 = ( j + 1 ) * step;
				const auto X = [&]( float f, float s ) { return m_centre.x + fx * f - fy * s; };
				const auto Y = [&]( float f, float s ) { return m_centre.y + fy * f + fx * s; };
				FloorLine( m_lines, X( a, b0 ), Y( a, b0 ), X( a, b1 ), Y( a, b1 ), 0.22f, 20, 78, 100, 0.55f );
				FloorLine( m_lines, X( b0, a ), Y( b0, a ), X( b1, a ), Y( b1, a ), 0.22f, 20, 78, 100, 0.55f );
			}
		// Arcs round the platform.
		const float arcs[4] = { 46.0f, 74.0f, 78.0f, 122.0f };
		for ( float r : arcs )
			for ( int i = 0; i < 72; ++i )
			{
				const float a0 = i * 5.0f * kRad, a1 = ( i + 1 ) * 5.0f * kRad;
				FloorLine( m_lines, m_character.x + cosf( a0 ) * r, m_character.y + sinf( a0 ) * r,
						   m_character.x + cosf( a1 ) * r, m_character.y + sinf( a1 ) * r, 0.28f, 30, 130,
						   160, 0.6f );
			}
		// The platform's light on the floor.
		for ( int i = 0; i < 48; ++i )
		{
			const float a0 = i * 7.5f * kRad, a1 = ( i + 1 ) * 7.5f * kRad, z = m_floor + 0.1f;
			const Vector o = { m_character.x, m_character.y, z };
			const float r = kPlatformSize * 1.25f;
			const V q[3] = { { o.x, o.y, z, Rgb( 24, 130, 175, 0.9f ), 0, 0 },
							 { o.x + cosf( a0 ) * r, o.y + sinf( a0 ) * r, z, 0, 0, 0 },
							 { o.x + cosf( a1 ) * r, o.y + sinf( a1 ) * r, z, 0, 0, 0 } };
			m_lines.insert( m_lines.end(), q, q + 3 );
		}
		// The trim, a double line at the top and the bottom.
		Band( m_lines, kWallRadius, kWallHalf, m_floor + 22.0f, 0.55f, 7.0f, 90, 225, 255, 0.85f );
		Band( m_lines, kWallRadius, kWallHalf, m_floor + 17.0f, 0.22f, 2.0f, 60, 170, 205, 0.6f );
		Band( m_lines, kWallRadius, kWallHalf, m_floor + 178.0f, 0.55f, 7.0f, 90, 225, 255, 0.85f );
		Band( m_lines, kWallRadius, kWallHalf, m_floor + 183.0f, 0.22f, 2.0f, 60, 170, 205, 0.6f );
		// A soft column of light over the pad, behind the character.
		for ( int i = 0; i < 40; ++i )
		{
			const float a0 = i * 9.0f * kRad, a1 = ( i + 1 ) * 9.0f * kRad, r = kPlatformSize * 0.24f;
			const auto P = [&]( float a, float z ) {
				return Vector{ m_character.x + cosf( a ) * r, m_character.y + sinf( a ) * r, m_character.z + z };
			};
			Quad( m_lines, P( a0, 34 ), P( a1, 34 ), P( a0, 0 ), P( a1, 0 ), 0, Rgb( 20, 110, 145, 0.14f ) );
		}
	}

	// The game's own equation sheets (white-on-clear masks), tinted, in two
	// layers: one still, one larger, behind and slowly rising.
	void Equations( Pass& p, float radius, float z, float height, float half, float k, float t )
	{
		if ( !m_equationsLoaded )
			return;
		const int seg = 5;   // strips to a tile: enough to curve
		for ( int layer = 0; layer < 2; ++layer )
		{
			const float r = layer ? radius * 1.12f : radius - 1.0f;
			const float size = layer ? height : height * 0.5f;       // a tile, units
			const float span = size / r / kRad;
			const int across = (int)( 2 * half / span ) + 1, rows = layer ? 1 : 2;
			const float bright = k * ( layer ? 0.40f : 1.0f );
			const float scroll = layer ? t * 0.006f : 0.0f;
			for ( int row = 0; row < rows; ++row )
				for ( int i = 0; i < across; ++i )
				{
					IDirect3DTexture9* tex = m_equations[( i * 3 + row * 4 + layer * 5 ) % 7];
					if ( !tex )
						continue;
					m_tris.clear();
					const float left = -across * span * 0.5f + i * span + ( row ? span * 0.5f : 0.0f );
					const float zt = z + height - row * size;
					for ( int s = 0; s < seg; ++s )
					{
						const float u0 = (float)s / seg, u1 = (float)( s + 1 ) / seg;
						const float o0 = left + span * u0, o1 = left + span * u1;
						const D3DCOLOR c0 = Rgb( 96, 214, 240, 1.0f, bright * WallFade( o0, half ) );
						const D3DCOLOR c1 = Rgb( 96, 214, 240, 1.0f, bright * WallFade( o1, half ) );
						Quad4( m_tris, Ring( r, m_yaw - o0, zt ), Ring( r, m_yaw - o1, zt ),
							   Ring( r, m_yaw - o0, zt - size ), Ring( r, m_yaw - o1, zt - size ), c0, c1,
							   c0, c1, u0, scroll, u1, scroll + 1.0f );
					}
					p.Texture( tex, true );
					p.Draw( m_tris );
				}
		}
		// The molecule chain the game runs along its borders, at the wall's foot.
		if ( m_border )
		{
			m_tris.clear();
			const int n = 60;
			for ( int i = 0; i < n; ++i )
			{
				const float o0 = -half + 2 * half * i / n, o1 = -half + 2 * half * ( i + 1 ) / n;
				const float ulen = radius * kRad / 110.0f;
				const float zb = z - 21.0f;
				const D3DCOLOR c0 = Rgb( 255, 255, 255, 0.7f * WallFade( o0, half ) );
				const D3DCOLOR c1 = Rgb( 255, 255, 255, 0.7f * WallFade( o1, half ) );
				Quad4( m_tris, Ring( radius - 1, m_yaw - o0, zb + 13 ), Ring( radius - 1, m_yaw - o1, zb + 13 ),
					   Ring( radius - 1, m_yaw - o0, zb ), Ring( radius - 1, m_yaw - o1, zb ), c0, c1, c0, c1,
					   o0 * ulen + t * 0.01f, 0.0f, o1 * ulen + t * 0.01f, 1.0f );
			}
			p.Blend( D3DBLEND_ONE, D3DBLEND_ONE, false );
			p.Texture( m_border, true );
			p.Draw( m_tris );
		}
	}

	void Platform( Pass& p, float t )
	{
		if ( m_mesh.empty() )
			return;
		const Vector at = { m_character.x, m_character.y, m_floor + 0.054f * kPlatformSize };
		if ( m_platform.empty() || m_platformAt.x != at.x || m_platformAt.y != at.y || m_platformAt.z != at.z )
		{
			m_platformAt = at;
			m_platform = m_mesh;
			const float c = cosf( m_yaw * kRad ), s = sinf( m_yaw * kRad );
			for ( V& v : m_platform )
			{
				const float x = v.x * kPlatformSize, y = v.y * kPlatformSize;
				v.x = at.x + x * c - y * s;
				v.y = at.y + x * s + y * c;
				v.z = at.z + v.z * kPlatformSize;
			}
		}
		p.Depth( true, true );
		p.Blend( D3DBLEND_ONE, D3DBLEND_ZERO, false );
		// A dark core: the mesh has hairline gaps, and the floor's light would
		// sparkle through them.
		p.Texture( nullptr, false );
		m_tris.clear();
		for ( int i = 0; i < 48; ++i )
		{
			const float a0 = i * 7.5f * kRad, a1 = ( i + 1 ) * 7.5f * kRad, r = kPlatformSize * 0.45f;
			const float z = at.z - 0.01f * kPlatformSize;
			const D3DCOLOR c = Rgb( 12, 18, 22, 1.0f );
			const V q[3] = { { at.x, at.y, z, c, 0, 0 },
							 { at.x + cosf( a0 ) * r, at.y + sinf( a0 ) * r, z, c, 0, 0 },
							 { at.x + cosf( a1 ) * r, at.y + sinf( a1 ) * r, z, c, 0, 0 } };
			m_tris.insert( m_tris.end(), q, q + 3 );
		}
		p.Draw( m_tris );
		p.Texture( m_platformTex, true );
		p.Draw( m_platform );
		// The lit strips again, over themselves, breathing.
		if ( m_platformTex )
		{
			p.Depth( true, false );
			p.device->SetRenderState( D3DRS_TEXTUREFACTOR,
									  Rgb( 90, 200, 255, 0.55f + 0.20f * sinf( t * 1.7f ), 1.0f ) );
			p.Blend( D3DBLEND_SRCALPHA, D3DBLEND_ONE, true );
			p.Texture( m_platformTex, true );
			p.device->SetTextureStageState( 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1 );
			p.device->SetTextureStageState( 0, D3DTSS_COLORARG1, D3DTA_TFACTOR );
			p.Draw( m_platform );
			p.device->SetTextureStageState( 0, D3DTSS_COLORARG1, D3DTA_TEXTURE );
		}
		p.Depth( false, false );
	}

	// The paused level: dimmed evenly (no depth to argue with the world's), then
	// the wall's lines and equations faintly over it.
	void DrawPauseBackdrop( int eye )
	{
		Pass p;
		if ( !p.Begin( eye, false ) )
		{
			++m_failed;
			return;
		}
		LoadArt( p.device );
		const CViewSetup* vs = Stereo().ViewSetup();
		Vector f, r, u;
		AnglesToBasis( vs->angles, f, r, u );
		const Vector from = Stereo().LifeEye( vs->origin );
		const auto P = [&]( float x, float y ) {
			return Vector{ from.x + ( f.x + r.x * x + u.x * y ) * 10.0f,
						   from.y + ( f.y + r.y * x + u.y * y ) * 10.0f,
						   from.z + ( f.z + r.z * x + u.z * y ) * 10.0f };
		};
		m_tris.clear();
		Quad( m_tris, P( -6, 6 ), P( 6, 6 ), P( -6, -6 ), P( 6, -6 ),
			  Rgb( 2, 16, 24, 1.0f, m_settings.pauseDim ), Rgb( 2, 16, 24, 1.0f, m_settings.pauseDim ) );
		p.Blend( D3DBLEND_SRCALPHA, D3DBLEND_INVSRCALPHA, false );
		p.Texture( nullptr, false );
		p.Draw( m_tris );

		const float radius = 150.0f, z = m_centre.z - 50.0f, h = 100.0f, half = 90.0f;
		p.Blend( D3DBLEND_SRCALPHA, D3DBLEND_ONE, true );
		Equations( p, radius, z, h, half, 0.20f, Seconds() );
		p.Additive();
		m_tris.clear();
		Band( m_tris, radius, half, z - 2.0f, 0.4f, 4.0f, 90, 225, 255, 0.6f );
		Band( m_tris, radius, half, z + h + 2.0f, 0.4f, 4.0f, 90, 225, 255, 0.6f );
		p.Draw( m_tris );
		p.End();
	}

	// ---- THE COLUMN OF BUTTONS ---------------------------------------------------

	float PanelYaw() const { return m_yaw - ( m_main ? kButtonsRight : 0.0f ); }
	float PanelSpan() const { return kColumnWidth / m_settings.buttonDistance / kRad; }
	float PanelHeight() const { return kColumnWidth * VRMenuUI::kMenuH / VRMenuUI::kMenuW; }
	float PanelTop() const { return m_centre.z + 22.0f; }

	void Point( IVRBackend& vr, const VRCamera& camera, const Vector& base )
	{
		m_laser = false;
		int hover = -1;
		const ControllerPose& hand = m_settings.useOffHand ? vr.RealOffHand() : vr.RealWeaponHand();
		if ( hand.valid )
		{
			const Vector o = camera.WorldOffsetForRoomPos( hand.position );
			m_from = { base.x + o.x, base.y + o.y, base.z + o.z };
			QAngle aim = ComposeWeaponAngles( hand.angles, m_settings.aimPitch, m_settings.aimYaw, 0.0f );
			aim.y = camera.RoomYawToWorld( aim.y );
			Vector d, r, u;
			AnglesToBasis( aim, d, r, u );
			m_laser = true;
			m_onPanel = false;
			m_to = { m_from.x + d.x * 60.0f, m_from.y + d.y * 60.0f, m_from.z + d.z * 60.0f };

			// Against the cylinder the column is a slice of, from inside it.
			const float R = m_settings.buttonDistance;
			const float px = m_from.x - m_centre.x, py = m_from.y - m_centre.y;
			const float a = d.x * d.x + d.y * d.y, b = px * d.x + py * d.y, c = px * px + py * py - R * R;
			const float disc = b * b - a * c;
			if ( a > 1e-5f && disc > 0.0f )
			{
				const float t = ( -b + sqrtf( disc ) ) / a;
				const Vector h = { m_from.x + d.x * t, m_from.y + d.y * t, m_from.z + d.z * t };
				const float yaw = atan2f( h.y - m_centre.y, h.x - m_centre.x ) / kRad;
				const float x = ( 0.5f - NormalizeAngle( yaw - PanelYaw() ) / PanelSpan() ) * VRMenuUI::kMenuW;
				const float y = ( PanelTop() - h.z ) / PanelHeight() * VRMenuUI::kMenuH;
				if ( t > 0.0f && x > 0.0f && x < VRMenuUI::kMenuW && y > 0.0f && y < VRMenuUI::kMenuH )
				{
					m_to = h;
					m_onPanel = true;
					for ( int i = 0; i < m_count; ++i )
					{
						float y0, y1;
						VRMenuUI::MenuButtonRow( m_count, i, y0, y1 );
						if ( y >= y0 && y <= y1 && x > VRMenuUI::kMenuButtonX && x < VRMenuUI::kMenuW - VRMenuUI::kMenuButtonX )
							hover = i;
					}
				}
			}
		}
		// A pad can also step through them. The step stands until the pointer
		// moves on to some other button.
		const int step = vr.Input().menuStep;
		if ( step && m_count > 0 )
		{
			const int from = m_hover >= 0 ? m_hover : ( step > 0 ? -1 : m_count );
			m_step = from + step < 0 ? 0 : from + step >= m_count ? m_count - 1 : from + step;
			m_stepPointer = hover;
		}
		if ( m_step >= m_count || ( hover >= 0 && hover != m_stepPointer ) )
			m_step = -1;
		if ( m_step >= 0 )
			hover = m_step;
		if ( hover != m_hover )
		{
			m_hover = hover;
			m_hoverChanged = hover >= 0;
			if ( hover >= 0 )
				FireHighlight( m_items[hover]->event );
		}
	}

	void DrawLaser( Pass& p )
	{
		if ( !m_laser )
			return;
		const CViewSetup* vs = Stereo().ViewSetup();
		const Vector d = { m_to.x - m_from.x, m_to.y - m_from.y, m_to.z - m_from.z };
		const Vector eye = Stereo().LifeEye( vs->origin );
		const Vector e = { m_from.x - eye.x, m_from.y - eye.y, m_from.z - eye.z };
		Vector s = MenuCross( d, e );
		p.Additive();
		m_tris.clear();
		if ( MenuNormalise( s ) )
			for ( int i = 0; i < 2; ++i )
			{
				const float w0 = i ? 0.05f : 0.20f, w1 = i ? 0.10f : 0.40f, k = i ? 1.0f : 0.25f;
				const D3DCOLOR near_ = Rgb( 90, 225, 255, k * 0.5f );
				const D3DCOLOR far_ = m_onPanel ? Rgb( 120, 235, 255, k ) : 0;
				Quad4( m_tris, { m_from.x + s.x * w0, m_from.y + s.y * w0, m_from.z + s.z * w0 },
					   { m_to.x + s.x * w1, m_to.y + s.y * w1, m_to.z + s.z * w1 },
					   { m_from.x - s.x * w0, m_from.y - s.y * w0, m_from.z - s.z * w0 },
					   { m_to.x - s.x * w1, m_to.y - s.y * w1, m_to.z - s.z * w1 }, near_, far_, near_, far_ );
			}
		if ( m_onPanel )
		{
			// The reticle: a ring and a dot, lying on the column.
			Vector out = { m_centre.x - m_to.x, m_centre.y - m_to.y, 0.0f };
			MenuNormalise( out );
			const Vector r = { -out.y, out.x, 0.0f };
			const auto P = [&]( float a, float k ) {
				return Vector{ m_to.x + out.x * 0.3f + r.x * cosf( a ) * k, m_to.y + out.y * 0.3f + r.y * cosf( a ) * k,
							   m_to.z + sinf( a ) * k };
			};
			const D3DCOLOR c = Rgb( 190, 250, 255, 1.0f );
			for ( int i = 0; i < 28; ++i )
			{
				const float a0 = i / 28.0f * 6.2831853f, a1 = ( i + 1 ) / 28.0f * 6.2831853f;
				Quad( m_tris, P( a0, 0.95f ), P( a1, 0.95f ), P( a0, 0.75f ), P( a1, 0.75f ), c, c );
				Quad( m_tris, P( a0, 0.20f ), P( a1, 0.20f ), P( a0, 0 ), P( a1, 0 ), c, c );
			}
		}
		p.Draw( m_tris );
	}

	// ---- THE GAME'S MENU ---------------------------------------------------------
	//
	// Offsets read out of this build's GameUI.dll and vgui2.dll, each proved
	// before use:
	//   +0x15bb7c  the CBasePanel (set beside its construction); vtable +0x11492c
	//   +0x5ca60   CBasePanel::RunMenuCommand( const char* ), slot 88 of it
	//   [this+0xb8] its CGameMenu; Panel slot 0 is GetVPanel
	//   +0x15bb78  the game event manager gameui_highlighted is fired through
	bool Bind()
	{
		if ( m_refused || !Stereo().VguiPanel() )
			return false;
		const uintptr_t ui = (uintptr_t)GetModuleHandleA( "GameUI.dll" );
		const uintptr_t vg = (uintptr_t)GetModuleHandleA( "vgui2.dll" );
		if ( !ui || !vg )
			return false;
		if ( !m_bound )
		{
			void** vt = VTableOf( Stereo().VguiPanel() );
			const int slots[5][2] = { { 15, 0x23ba0 }, { 17, 0x23be0 }, { 18, 0x23bf0 }, { 19, 0x23c10 }, { 23, 0x23c60 } };
			bool ok = true;
			for ( const auto& s : slots )
				ok = ok && (uintptr_t)vt[s[0]] - vg == (uintptr_t)s[1];
			static const unsigned char code[] = { 0x56, 0x8b, 0x74, 0x24, 0x08, 0x57, 0x68 };
			ok = ok && SafeEqual( (const void*)( ui + 0x5ca60 ), code, sizeof( code ) );
			if ( !ok )
			{
				m_refused = true;
				LogWarn( "menu scene: buttons OFF -- GameUI.dll or vgui2.dll is not the build this "
						 "was read from. The game's own list is shown instead." );
				return false;
			}
		}
		m_base = *reinterpret_cast<void**>( ui + 0x15bb7c );
		if ( !m_base || *reinterpret_cast<uintptr_t*>( m_base ) != ui + 0x11492c )
			return m_bound = false;
		void* menu = *reinterpret_cast<void**>( (char*)m_base + 0xb8 );
		if ( !menu )
			return m_bound = false;
		m_menuPanel = VCall<0, unsigned int>( menu );
		m_basePanel = VCall<0, unsigned int>( m_base );
		m_events = *reinterpret_cast<void**>( ui + 0x15bb78 );
		if ( !m_bound )
			Log( "menu scene: GameUI bound -- its commands and entries drive the buttons" );
		return m_bound = m_menuPanel != 0;
	}

	static bool SafeEqual( const void* a, const void* b, size_t n )
	{
		__try
		{
			return memcmp( a, b, n ) == 0;
		}
		__except ( EXCEPTION_EXECUTE_HANDLER )
		{
			return false;
		}
	}

	static const char* PanelName( unsigned int p ) { return VCall<35, const char*, unsigned int>( Stereo().VguiPanel(), p ); }
	static bool PanelVisible( unsigned int p ) { return VCall<15, bool, unsigned int>( Stereo().VguiPanel(), p ); }

	// The entries the game is showing right now, in its order.
	bool ReadItems()
	{
		static const Entry known[] = {
			{ "#GameUI_GameMenu_ResumeGame", "RESUME GAME", "ResumeGame", "resume game" },
			{ "#GameUI_GameMenu_NewGame", "NEW GAME", "OpenNewGameDialog", "new game" },
			{ "#GameUI_ArenaMode", "PLAY ARENA", "OpenArenaModeDialog", nullptr },
			{ "#GameUI_GameMenu_LoadGame", "LOAD GAME", "OpenLoadGameDialog", "load game" },
			{ "#GameUI_GameMenu_SaveGame", "SAVE GAME", "OpenSaveGameDialog", "save game" },
			{ "#GameUI_Stats", "STATS", "engine OpenStatsPanel", nullptr },
			{ "#GameUI_GameMenu_Options", "OPTIONS", "OpenOptionsDialog", "options" },
			{ "#GameUI_GameMenu_Quit", "QUIT", "Quit", "quit" },
		};
		m_count = 0;
		if ( !PanelVisible( m_menuPanel ) || !PanelVisible( m_basePanel ) )
			return false;
		void* ip = Stereo().VguiPanel();
		const int n = VCall<17, int, unsigned int>( ip, m_menuPanel );
		for ( int i = 0; i < n && m_count < MenuButtonsView::kMax; ++i )
		{
			const unsigned int c = VCall<18, unsigned int, unsigned int, int>( ip, m_menuPanel, i );
			const char* name = c && PanelVisible( c ) ? PanelName( c ) : nullptr;
			if ( !name )
				continue;
			for ( const Entry& e : known )
				if ( !strcmp( e.name, name ) )
					m_items[m_count++] = &e;
		}
		return m_count > 0;
	}

	// A window of the game's over the menu: a popup, not the list itself, and
	// either GameUI's or a real window's size.
	bool IsDialog( unsigned int p, const char* name )
	{
		void* ip = Stereo().VguiPanel();
		if ( !VCall<23, bool, unsigned int>( ip, p ) || !PanelVisible( p ) )
			return false;
		int w = 0, h = 0;
		VCall<5, void, unsigned int, int&, int&>( ip, p, w, h );
		unsigned int sw = 0, sh = 0;
		Stereo().BackbufferSize( sw, sh );
		if ( w < 100 || h < 50 || !sw || !sh )
			return false;
		bool ours = false;
		int guard = 0;
		for ( unsigned int q = VCall<19, unsigned int, unsigned int>( ip, p ); q && guard < 16; ++guard )
		{
			ours = ours || q == m_basePanel;
			q = VCall<19, unsigned int, unsigned int>( ip, q );
		}
		const bool dialog = ours || ( w < (int)( sw * 0.9f ) && h < (int)( sh * 0.9f ) );
		// Each one once, so a window that wrongly hides the buttons has a name.
		if ( m_loggedPopups < 24 && name )
		{
			unsigned int hash = 2166136261u;
			for ( const char* s = name; *s; ++s )
				hash = ( hash ^ (unsigned char)*s ) * 16777619u;
			bool seen = false;
			for ( int i = 0; i < m_loggedPopups; ++i )
				seen = seen || m_popupHash[i] == hash;
			if ( !seen )
			{
				m_popupHash[m_loggedPopups++] = hash;
				Log( "menu scene: window \"%s\" %dx%d -> %s", name, w, h,
					 dialog ? "a dialog, the buttons step aside" : "ignored" );
			}
		}
		return dialog;
	}

	void RunCommand( const char* command )
	{
		const uintptr_t ui = (uintptr_t)GetModuleHandleA( "GameUI.dll" );
		if ( !ui || !m_base )
			return;
		using Fn = void( __thiscall* )( void*, const char* );
		reinterpret_cast<Fn>( ui + 0x5ca60 )( m_base, command );
	}

	// What makes the character turn and speak: the game fires this as its own
	// entries are pointed at.
	void FireHighlight( const char* button )
	{
		if ( !button || !m_events )
			return;
		void* e = VCall<6, void*, const char*, bool>( m_events, "gameui_highlighted", false );
		if ( !e )
			return;
		VCall<12, void, const char*, const char*>( e, "buttonname", button );
		VCall<7, bool, void*, bool>( m_events, e, false );
	}

	// ---- ART ---------------------------------------------------------------------

	void LoadArt( IDirect3DDevice9* device )
	{
		if ( m_artDevice == device )
			return;
		// Managed textures: a reset keeps them, a new device does not.
		m_artDevice = device;
		m_equationsLoaded = 0;
		for ( int i = 0; i < 7; ++i )
		{
			wchar_t rel[96];
			_snwprintf_s( rel, _TRUNCATE, L"SE1\\materials\\start_menu\\Equations_blue_0%d.vtf", i + 1 );
			m_equations[i] = LoadVtf( device, rel );
			m_equationsLoaded += m_equations[i] ? 1 : 0;
		}
		m_border = LoadVtf( device, L"SE1\\materials\\start_menu\\border_02.vtf" );
		m_logo = LoadVtf( device, L"SE1\\materials\\start_menu\\SIN_LOGO.vtf" );
		LoadPlatform( device );
		LogState();
	}

	static bool ReadAll( const wchar_t* rel, std::vector<unsigned char>& out )
	{
		FILE* f = nullptr;
		if ( _wfopen_s( &f, SiblingPath( rel ), L"rb" ) || !f )
			return false;
		fseek( f, 0, SEEK_END );
		const long n = ftell( f );
		fseek( f, 0, SEEK_SET );
		bool ok = n > 0 && n < 32 * 1024 * 1024;
		if ( ok )
		{
			out.resize( (size_t)n );
			ok = fread( out.data(), 1, out.size(), f ) == out.size();
		}
		fclose( f );
		return ok;
	}

	static size_t LevelSize( unsigned int w, unsigned int h, D3DFORMAT f )
	{
		return (size_t)( ( w + 3 ) / 4 ) * ( ( h + 3 ) / 4 ) * ( f == D3DFMT_DXT1 ? 8 : 16 );
	}

	// `at( level )` is the level's offset in `d`.
	template <typename At>
	static IDirect3DTexture9* Upload( IDirect3DDevice9* device, const std::vector<unsigned char>& d,
									  unsigned int w, unsigned int h, unsigned int levels, D3DFORMAT fmt, At at )
	{
		IDirect3DTexture9* tex = nullptr;
		if ( FAILED( device->CreateTexture( w, h, levels, 0, fmt, D3DPOOL_MANAGED, &tex, nullptr ) ) || !tex )
			return nullptr;
		for ( unsigned int l = 0; l < levels; ++l )
		{
			const unsigned int lw = w >> l ? w >> l : 1, lh = h >> l ? h >> l : 1;
			const size_t size = LevelSize( lw, lh, fmt ), off = at( l );
			const unsigned int lines = ( lh + 3 ) / 4;
			const size_t row = size / lines;
			D3DLOCKED_RECT r;
			if ( off > d.size() || size > d.size() - off || FAILED( tex->LockRect( l, &r, nullptr, 0 ) ) )
			{
				tex->Release();
				return nullptr;
			}
			for ( unsigned int y = 0; y < lines; ++y )
				memcpy( (unsigned char*)r.pBits + y * r.Pitch, d.data() + off + y * row, row );
			tex->UnlockRect( l );
		}
		return tex;
	}

	// A plain VTF: one frame, DXT1 / 3 / 5, its levels stored smallest first and
	// ending at the end of the file.
	static IDirect3DTexture9* LoadVtf( IDirect3DDevice9* device, const wchar_t* rel )
	{
		std::vector<unsigned char> d;
		if ( !ReadAll( rel, d ) || d.size() < 64 || memcmp( d.data(), "VTF", 4 ) )
			return nullptr;
		const unsigned int w = *(unsigned short*)&d[16], h = *(unsigned short*)&d[18];
		const int f = *(int*)&d[52];
		const D3DFORMAT fmt = f == 13 ? D3DFMT_DXT1 : f == 14 ? D3DFMT_DXT3 : f == 15 ? D3DFMT_DXT5 : D3DFMT_UNKNOWN;
		const unsigned int levels = d[56];
		if ( fmt == D3DFMT_UNKNOWN || *(unsigned short*)&d[24] != 1 || !w || !h || w > 4096 || h > 4096 ||
			 !levels || levels > 13 )
			return nullptr;
		return Upload( device, d, w, h, levels, fmt, [&]( unsigned int level ) {
			size_t back = 0;
			for ( unsigned int l = 0; l <= level; ++l )
				back += LevelSize( w >> l ? w >> l : 1, h >> l ? h >> l : 1, fmt );
			return back > d.size() ? d.size() : d.size() - back;
		} );
	}

	// tools/make_menu_platform.py's two files.
	void LoadPlatform( IDirect3DDevice9* device )
	{
		std::vector<unsigned char> d;
		m_platform.clear();
		m_platformTex = nullptr;
		if ( ReadAll( L"sinvr_menu\\platform.tex", d ) && d.size() > 16 && !memcmp( d.data(), "SVT1", 4 ) )
		{
			const unsigned int* q = (const unsigned int*)&d[4];
			const unsigned int w = q[0], h = q[1], levels = q[2];
			if ( w && h && w <= 4096 && h <= 4096 && levels && levels <= 13 )
				m_platformTex = Upload( device, d, w, h, levels, D3DFMT_DXT5, [&]( unsigned int level ) {
					size_t off = 16;
					for ( unsigned int l = 0; l < level; ++l )
						off += LevelSize( w >> l, h >> l, D3DFMT_DXT5 );
					return off;
				} );
		}
		if ( !m_mesh.empty() )
			return;
		if ( !ReadAll( L"sinvr_menu\\platform.mesh", d ) || d.size() < 8 || memcmp( d.data(), "SVM1", 4 ) )
			return;
		const unsigned int n = *(unsigned int*)&d[4];
		if ( !n || n > 300000 || d.size() - 8 < (size_t)n * 32 )
			return;
		const float* f = (const float*)&d[8];
		m_mesh.reserve( n );
		for ( unsigned int i = 0; i < n; ++i, f += 8 )
		{
			// Lit once: from above, and a cool fill from the wall in front.
			const float up = f[5] > 0 ? f[5] : 0, side = 0.5f + 0.5f * f[3];
			const float k = 0.42f + 0.42f * up + 0.16f * side;
			m_mesh.push_back( { f[0], f[1], f[2], m_platformTex ? Rgb( 235, 248, 255, k ) : Rgb( 30, 90, 115, k ), f[6], f[7] } );
		}
	}

	MenuSceneSettings m_settings;
	VRMenuUI* m_ui = nullptr;

	// Placement.
	bool m_main = false;
	Vector m_character = {}, m_centre = {};
	float m_floor = 0.0f, m_yaw = 0.0f;
	unsigned int m_recentre = 0, m_placedRecentre = 0;
	bool m_placePause = true;

	// The menu.
	bool m_menuUp = false, m_live = false, m_hideList = false;
	unsigned int m_backdrops = 0;
	int m_step = -1, m_stepPointer = -1;
	const char* m_version = "";
	char m_footer[96] = {};
	bool m_dialog = false, m_dialogSeen = false;
	bool m_wasHeld = false, m_waitRelease = false;
	bool m_clicked = false, m_hoverChanged = false;
	const Entry* m_items[MenuButtonsView::kMax] = {};
	int m_count = 0, m_hover = -1;
	bool m_laser = false, m_onPanel = false;
	Vector m_from = {}, m_to = {};

	// GameUI.
	bool m_bound = false, m_refused = false;
	void* m_base = nullptr;
	void* m_events = nullptr;
	unsigned int m_menuPanel = 0, m_basePanel = 0;
	unsigned int m_popupHash[24] = {};
	int m_loggedPopups = 0;

	// Drawing.
	int m_eye = 0;
	bool m_uiPending = false, m_panelOk = false;
	Tris m_wall, m_floorTris, m_lines, m_tris, m_mesh, m_platform;
	Vector m_builtFor = {}, m_platformAt = {};
	IDirect3DDevice9* m_artDevice = nullptr;
	IDirect3DTexture9* m_equations[7] = {};
	IDirect3DTexture9* m_border = nullptr;
	IDirect3DTexture9* m_logo = nullptr;
	IDirect3DTexture9* m_platformTex = nullptr;
	int m_equationsLoaded = 0;
	unsigned int m_frame = 0, m_rooms = 0, m_columns = 0, m_failed = 0, m_clicks = 0;
};

} // namespace sinvr
