// The VR settings menu, on the mod's side: opening and closing it, placing its
// panel in the room, pointing at it with the gun hand, and drawing it into both
// eyes. The window itself -- ImGui, the settings table's widgets -- is
// vr_menu_ui.cpp; this file never sees ImGui.
//
// ---- THE PANEL ----------------------------------------------------------------
//
// A square, ROOM-locked: placed in front of the head when the menu opens (and on
// a recentre, or when its own distance / size / height settings change), then
// left where it is, so you can lean in and look around it. It is kept in room
// coordinates and taken to the world every frame through the same mapping as
// the hands, so it stays put relative to you whatever the game does.
//
// ---- DRAWING ----------------------------------------------------------------------
//
// After each eye's scene, like the weapon wheel: the four corners projected
// with that eye's own view, drawn as one textured quad with a per-vertex 1/w so
// the texture stays straight when the panel is seen at an angle. No depth: it
// is over everything, which is what a settings panel should be. ImGui renders
// into the texture once a frame, in the first eye's slot.
//
// ---- WHILE IT IS OPEN -----------------------------------------------------------
//
// The game gets no input from the controllers at all -- dllmain skips the whole
// gameplay input block and releases everything, exactly as for the pause menu.
// The gun still follows the hand, which is what you point with.
#pragma once

#include <windows.h>
#include <d3d9.h>
#include <math.h>
#include "vr_menu_ui.h"
#include "../render/stereo.h"
#include "../render/d3d9_present_hook.h"
#include "../render/draw_probe.h"
#include "../vr/vr_backend.h"
#include "../vr_camera.h"
#include "../../common/log.h"

namespace sinvr {

struct VRMenuSettings
{
	float distance = 40.0f;   // units to the panel (about a metre)
	float width = 40.0f;      // degrees across
	float pitch = -8.0f;      // degrees above eye level (negative: below)
	float aimPitch = 58.0f;   // the pointing correction (menu_pointer_pitch)
	float aimYaw = 0.0f;
};

class VRSettingsMenu
{
public:
	VRMenuUI& UI() { return m_ui; }
	void SetSettings( const VRMenuSettings& s )
	{
		const bool moved = s.distance != m_settings.distance || s.width != m_settings.width ||
						   s.pitch != m_settings.pitch;
		m_settings = s;
		if ( moved )
			m_placeAgain = true;   // so a slider shows its effect where you look
	}
	const VRMenuSettings& Settings() const { return m_settings; }

	bool IsOpen() const { return m_open; }

	void Open( IVRBackend& vr )
	{
		if ( m_open )
			return;
		m_open = true;
		m_opening = true;
		m_placeAgain = true;
		m_openedMs = GetTickCount();
		++m_opens;
		vr.Vibrate( vr.IsLeftHanded() ? kHandLeft : kHandRight, 0.03f, 160.0f, 0.5f );
		Log( "vr menu: opened" );
	}
	void Close( const char* why = "asked" )
	{
		if ( !m_open )
			return;
		m_open = false;
		m_haveWorld = false;
		Log( "vr menu: closed (%s)", why );
	}
	void Recentred() { m_placeAgain = true; }

	// Once a frame in gameplay with the menu open, after the camera, with the
	// viewmodel's base (the same base the hands are drawn from).
	void Update( IVRBackend& vr, const VRCamera& camera, const Vector& base, float dt )
	{
		if ( !m_open )
			return;
		const VRInputState& in = vr.Input();

		// Closing: the move stick's click -- the same control that opened it,
		// but not the tail of the double click that did.
		if ( in.moveClickPressed && GetTickCount() - m_openedMs > 400 )
		{
			Close( "move stick clicked" );
			return;
		}

		const HmdPose& hmd = vr.Hmd();
		if ( m_placeAgain && hmd.valid )
		{
			Place( hmd );
			m_placeAgain = false;
		}
		if ( !m_placed )
			return;

		// Room -> world, every frame.
		for ( int i = 0; i < 4; ++i )
		{
			const Vector o = camera.WorldOffsetForRoomPos( m_roomCorner[i] );
			m_corner[i] = { base.x + o.x, base.y + o.y, base.z + o.z };
		}
		m_haveWorld = true;

		// The pointer: the gun hand, with the same tilt correction the game
		// menu's pointer uses.
		m_input = MenuInput();
		m_laser = false;
		const ControllerPose& hand = vr.RealWeaponHand();
		if ( hand.valid )
		{
			const Vector ho = camera.WorldOffsetForRoomPos( hand.position );
			const Vector origin = { base.x + ho.x, base.y + ho.y, base.z + ho.z };
			QAngle aimed = ComposeWeaponAngles( hand.angles, m_settings.aimPitch,
												m_settings.aimYaw, 0.0f );
			aimed.y = camera.RoomYawToWorld( aimed.y );
			Vector dir, r, u;
			AnglesToBasis( aimed, dir, r, u );

			// Panel axes from its corners: 0 top-left, 1 top-right, 2 bottom-left.
			const Vector R = Sub( m_corner[1], m_corner[0] );
			const Vector D = Sub( m_corner[2], m_corner[0] );
			const Vector n = Cross( R, D );
			const float denom = Dot( dir, n );
			m_laserFrom = origin;
			m_laserTo = { origin.x + dir.x * 24.0f, origin.y + dir.y * 24.0f,
						  origin.z + dir.z * 24.0f };
			m_laser = true;
			m_laserHit = false;
			if ( fabsf( denom ) > 1e-6f )
			{
				const float t = Dot( Sub( m_corner[0], origin ), n ) / denom;
				if ( t > 0.0f )
				{
					const Vector p = { origin.x + dir.x * t, origin.y + dir.y * t,
									   origin.z + dir.z * t };
					const Vector rel = Sub( p, m_corner[0] );
					const float uu = Dot( rel, R ) / Dot( R, R );
					const float vv = Dot( rel, D ) / Dot( D, D );
					if ( uu >= 0.0f && uu <= 1.0f && vv >= 0.0f && vv <= 1.0f )
					{
						m_input.pointerValid = true;
						m_input.u = uu;
						m_input.v = vv;
						m_laserTo = p;
						m_laserHit = true;
					}
				}
			}
		}
		m_input.click = in.weaponTrigger;
		// The turn stick scrolls: a few lines a second at full tilt.
		const float sy = in.turnY;
		if ( fabsf( sy ) > 0.3f )
			m_input.scroll = sy * dt * 6.0f;
		m_dt = dt;
	}

	// Once per eye pass, after the scene.
	void Draw( int eye )
	{
		if ( !m_open || !m_haveWorld )
			return;
		IDirect3DDevice9* device = D3D9Device();
		if ( !device )
			return;
		const CViewSetup* vs = Stereo().OwnsViewSetup() ? Stereo().ViewSetup() : nullptr;
		if ( !vs )
			return;

		if ( eye == 0 || !m_ui.Texture() )
		{
			m_frameOk = m_ui.Frame( device, m_input, m_dt, m_opening );
			m_opening = false;
			m_input.scroll = 0.0f;   // once, not per eye
			if ( m_ui.CloseRequested() )
			{
				Close( "the panel's close button" );
				return;
			}
		}
		if ( !m_frameOk || !m_ui.Texture() )
			return;

		m_eyeOrigin = Stereo().LifeEye( vs->origin );
		Matrix3x4 axes;
		BodyAngle( vs->angles, axes );
		m_eyeAxes = axes;
		m_eye = eye;

		TexVertex q[4];
		const float uv[4][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 1 } };
		for ( int i = 0; i < 4; ++i )
		{
			float px, py, w;
			if ( !Project( m_corner[i], px, py, w ) )
				return;   // a corner behind the eye: an unclipped quad would fold
			q[i] = { px - 0.5f, py - 0.5f, 0.5f, 1.0f / w, uv[i][0], uv[i][1] };
		}

		// The laser: a thin strip from the hand to where it points, and a dot.
		ColVertex laser[12];
		int nl = 0;
		if ( m_laser )
		{
			float ax, ay, aw, bx, by, bw;
			if ( Project( m_laserFrom, ax, ay, aw ) && Project( m_laserTo, bx, by, bw ) )
			{
				const D3DCOLOR c = m_laserHit ? 0xE040E0FF : 0x804060C0;
				float dx = bx - ax, dy = by - ay;
				const float l = sqrtf( dx * dx + dy * dy );
				if ( l > 1.0f )
				{
					const float nx = -dy / l * 1.5f, ny = dx / l * 1.5f;
					const ColVertex a0 = { ax + nx, ay + ny, 0.5f, 1.0f, c };
					const ColVertex a1 = { ax - nx, ay - ny, 0.5f, 1.0f, c };
					const ColVertex b0 = { bx + nx, by + ny, 0.5f, 1.0f, c };
					const ColVertex b1 = { bx - nx, by - ny, 0.5f, 1.0f, c };
					laser[nl++] = a0; laser[nl++] = b0; laser[nl++] = a1;
					laser[nl++] = a1; laser[nl++] = b0; laser[nl++] = b1;
				}
			}
		}

		Submit( device, q, laser, nl );
	}

	void DeviceLost() { m_ui.DeviceLost(); }

	void LogState() const
	{
		Log( "vr menu: %s | opened %u time(s) | %u panel frame(s), %u failed, %u eye draw(s), "
			 "%u failed | panel %.0fu away, %.0f deg wide, %.0f deg pitch",
			 m_open ? "OPEN" : "closed", m_opens, m_ui.Frames(), m_ui.Failures(), m_draws,
			 m_failed, m_settings.distance, m_settings.width, m_settings.pitch );
	}

private:
	struct TexVertex
	{
		float x, y, z, rhw;
		float u, v;
	};
	struct ColVertex
	{
		float x, y, z, rhw;
		D3DCOLOR color;
	};

	static Vector Sub( const Vector& a, const Vector& b ) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
	static float Dot( const Vector& a, const Vector& b ) { return a.x * b.x + a.y * b.y + a.z * b.z; }
	static Vector Cross( const Vector& a, const Vector& b )
	{
		return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
	}

	// Source's AngleMatrix: column 0 forward, 1 left, 2 up.
	static void BodyAngle( const QAngle& a, Matrix3x4& m )
	{
		const float d = 0.01745329252f;
		const float sp = sinf( a.x * d ), cp = cosf( a.x * d );
		const float sy = sinf( a.y * d ), cy = cosf( a.y * d );
		const float sr = sinf( a.z * d ), cr = cosf( a.z * d );
		m.m[0][0] = cp * cy;
		m.m[1][0] = cp * sy;
		m.m[2][0] = -sp;
		m.m[0][1] = sr * sp * cy + cr * -sy;
		m.m[1][1] = sr * sp * sy + cr * cy;
		m.m[2][1] = sr * cp;
		m.m[0][2] = cr * sp * cy + -sr * -sy;
		m.m[1][2] = cr * sp * sy + -sr * cy;
		m.m[2][2] = cr * cp;
		m.m[0][3] = m.m[1][3] = m.m[2][3] = 0.0f;
	}

	// Room placement: in front of the head along its level forward, at the
	// panel's pitch, square to the head.
	void Place( const HmdPose& hmd )
	{
		const float yr = hmd.angles.y * 0.01745329252f;
		const float pr = m_settings.pitch * 0.01745329252f;
		const Vector g = { cosf( yr ), sinf( yr ), 0.0f };
		const Vector right = { sinf( yr ), -cosf( yr ), 0.0f };
		const Vector d = { g.x * cosf( pr ), g.y * cosf( pr ), sinf( pr ) };
		const Vector up = { -g.x * sinf( pr ), -g.y * sinf( pr ), cosf( pr ) };
		const float dist = m_settings.distance;
		const float half = dist * tanf( m_settings.width * 0.5f * 0.01745329252f );
		const Vector c = { hmd.position.x + d.x * dist, hmd.position.y + d.y * dist,
						   hmd.position.z + d.z * dist };
		const float sx[4] = { -1, 1, -1, 1 }, sz[4] = { 1, 1, -1, -1 };
		for ( int i = 0; i < 4; ++i )
			m_roomCorner[i] = { c.x + right.x * half * sx[i] + up.x * half * sz[i],
								c.y + right.y * half * sx[i] + up.y * half * sz[i],
								c.z + right.z * half * sx[i] + up.z * half * sz[i] };
		m_placed = true;
	}

	bool Project( const Vector& w, float& px, float& py, float& depth ) const
	{
		const Vector c = Sub( w, m_eyeOrigin );
		const Matrix3x4& m = m_eyeAxes;
		const float fwd = c.x * m.m[0][0] + c.y * m.m[1][0] + c.z * m.m[2][0];
		const float left = c.x * m.m[0][1] + c.y * m.m[1][1] + c.z * m.m[2][1];
		const float up = c.x * m.m[0][2] + c.y * m.m[1][2] + c.z * m.m[2][2];
		if ( fwd < 1.0f )
			return false;
		depth = fwd;
		return Stereo().ProjectTangentToBackbuffer( -left / fwd, up / fwd, m_eye, px, py );
	}

	void Submit( IDirect3DDevice9* device, const TexVertex* quad, const ColVertex* laser, int nl )
	{
		unsigned int bbW = 0, bbH = 0;
		Stereo().BackbufferSize( bbW, bbH );
		if ( bbW == 0 || bbH == 0 )
			return;
		IDirect3DSurface9* backBuffer = nullptr;
		if ( FAILED( device->GetBackBuffer( 0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer ) ) ||
			 !backBuffer )
			return;
		IDirect3DSurface9* savedTarget = nullptr;
		device->GetRenderTarget( 0, &savedTarget );
		const bool needRebind = ( savedTarget != backBuffer );
		IDirect3DStateBlock9* saved = nullptr;
		if ( FAILED( device->CreateStateBlock( D3DSBT_ALL, &saved ) ) || !saved )
		{
			if ( savedTarget )
				savedTarget->Release();
			backBuffer->Release();
			++m_failed;
			return;
		}
		bool bound = !needRebind;
		if ( needRebind )
			bound = SUCCEEDED( device->SetRenderTarget( 0, backBuffer ) );
		bool drew = false;
		if ( bound )
		{
			D3DVIEWPORT9 full = { 0, 0, bbW, bbH, 0.0f, 1.0f };
			device->SetViewport( &full );
			device->SetVertexShader( nullptr );
			device->SetPixelShader( nullptr );
			device->SetRenderState( D3DRS_ZENABLE, D3DZB_FALSE );
			device->SetRenderState( D3DRS_ZWRITEENABLE, FALSE );
			device->SetRenderState( D3DRS_STENCILENABLE, FALSE );
			device->SetRenderState( D3DRS_ALPHATESTENABLE, FALSE );
			device->SetRenderState( D3DRS_ALPHABLENDENABLE, TRUE );
			device->SetRenderState( D3DRS_SEPARATEALPHABLENDENABLE, FALSE );
			device->SetRenderState( D3DRS_BLENDOP, D3DBLENDOP_ADD );
			device->SetRenderState( D3DRS_CULLMODE, D3DCULL_NONE );
			device->SetRenderState( D3DRS_LIGHTING, FALSE );
			device->SetRenderState( D3DRS_FOGENABLE, FALSE );
			device->SetRenderState( D3DRS_SCISSORTESTENABLE, FALSE );
			device->SetRenderState( D3DRS_COLORWRITEENABLE, 0x7 );
			device->SetRenderState( D3DRS_SRGBWRITEENABLE, FALSE );
			device->SetRenderState( D3DRS_FILLMODE, D3DFILL_SOLID );
			device->SetRenderState( D3DRS_SHADEMODE, D3DSHADE_GOURAUD );
			device->SetTextureStageState( 1, D3DTSS_COLOROP, D3DTOP_DISABLE );
			device->SetTextureStageState( 1, D3DTSS_ALPHAOP, D3DTOP_DISABLE );

			// The panel: premultiplied alpha.
			device->SetRenderState( D3DRS_SRCBLEND, D3DBLEND_ONE );
			device->SetRenderState( D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA );
			device->SetFVF( D3DFVF_XYZRHW | D3DFVF_TEX1 );
			device->SetTexture( 0, m_ui.Texture() );
			device->SetTextureStageState( 0, D3DTSS_TEXCOORDINDEX, 0 );
			device->SetTextureStageState( 0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE );
			device->SetTextureStageState( 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1 );
			device->SetTextureStageState( 0, D3DTSS_COLORARG1, D3DTA_TEXTURE );
			device->SetTextureStageState( 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1 );
			device->SetTextureStageState( 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE );
			device->SetSamplerState( 0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR );
			device->SetSamplerState( 0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR );
			device->SetSamplerState( 0, D3DSAMP_MIPFILTER, D3DTEXF_NONE );
			device->SetSamplerState( 0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP );
			device->SetSamplerState( 0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP );
			device->SetSamplerState( 0, D3DSAMP_SRGBTEXTURE, FALSE );
			HRESULT hr = g_originalDrawPrimUP
				? g_originalDrawPrimUP( device, D3DPT_TRIANGLESTRIP, 2, quad, sizeof( TexVertex ) )
				: device->DrawPrimitiveUP( D3DPT_TRIANGLESTRIP, 2, quad, sizeof( TexVertex ) );
			drew = SUCCEEDED( hr );

			// The laser: ordinary alpha.
			if ( nl > 0 )
			{
				device->SetRenderState( D3DRS_SRCBLEND, D3DBLEND_SRCALPHA );
				device->SetFVF( D3DFVF_XYZRHW | D3DFVF_DIFFUSE );
				device->SetTexture( 0, nullptr );
				device->SetTextureStageState( 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE );
				device->SetTextureStageState( 0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE );
				if ( g_originalDrawPrimUP )
					g_originalDrawPrimUP( device, D3DPT_TRIANGLELIST, (UINT)( nl / 3 ), laser,
										  sizeof( ColVertex ) );
				else
					device->DrawPrimitiveUP( D3DPT_TRIANGLELIST, (UINT)( nl / 3 ), laser,
											 sizeof( ColVertex ) );
			}
		}
		saved->Apply();
		if ( savedTarget )
		{
			if ( needRebind && bound )
			{
				device->SetRenderTarget( 0, savedTarget );
				saved->Apply();
			}
			savedTarget->Release();
		}
		saved->Release();
		backBuffer->Release();
		if ( drew )
			++m_draws;
		else
			++m_failed;
	}

	VRMenuUI m_ui;
	VRMenuSettings m_settings;
	bool m_open = false;
	bool m_opening = false;
	bool m_placeAgain = true;
	bool m_placed = false;
	bool m_haveWorld = false;
	bool m_frameOk = false;
	DWORD m_openedMs = 0;
	Vector m_roomCorner[4];
	Vector m_corner[4];
	MenuInput m_input;
	float m_dt = 1.0f / 90.0f;
	bool m_laser = false;
	bool m_laserHit = false;
	Vector m_laserFrom = { 0, 0, 0 };
	Vector m_laserTo = { 0, 0, 0 };
	Vector m_eyeOrigin = { 0, 0, 0 };
	Matrix3x4 m_eyeAxes = {};
	int m_eye = 0;
	unsigned int m_opens = 0;
	unsigned int m_draws = 0;
	unsigned int m_failed = 0;
};

} // namespace sinvr
