#pragma once

// ---- THE VR HUD: THE GUN-HAND AMMO PANEL --------------------------------------
//
// hud_mode: 0 vanilla (the game's own HUD only), 1 immersive, 2 hardcore.
//
// The ammo panel sits on the INSIDE of the gun hand's wrist -- the palm side --
// facing the way the palm faces. Holding a gun level the palm faces sideways
// and the panel is edge-on, out of the way; turn the wrist inward and it turns
// to face you and fades in. Text runs with its top towards the fingers, like a
// watch worn on the inside of the wrist.
//
//   immersive: magazine / carried, alt ammo, five grenade dots
//   hardcore:  alt ammo only (the magazine is read off the magazine itself, and
//              the grenades off the belt)
//
// The panel itself is drawn by ImGui into a texture (VRMenuUI::HudFrame) and put
// in the world as one quad per eye, after the scene, like the settings menu.

#include <windows.h>
#include <d3d9.h>
#include <math.h>
#include "stereo.h"
#include "d3d9_present_hook.h"
#include "weapon_wheel.h"
#include "../ui/vr_menu_ui.h"
#include "../vr_camera.h"
#include "../../common/log.h"

namespace sinvr {

enum HudMode
{
	kHudVanilla = 0,
	kHudImmersive = 1,
	kHudHardcore = 2,
};

struct HudSettings
{
	int mode = kHudImmersive;   // hud_mode
	float forward = -5.0f;      // hud_ammo_forward: along the gun from the hand
	float up = -1.5f;           // hud_ammo_up
	float out = 2.5f;           // hud_ammo_out: off the palm side
	float width = 3.1f;         // hud_ammo_size: units across
	float showAngle = 35.0f;    // hud_ammo_show_angle: shows once the panel faces
								// within this many degrees of your eye (fades
								// over the last 10)
	// The off-wrist panel: health ring, air / flashlight / mutagen bars.
	float wristForward = -7.0f;   // hud_wrist_forward: along the forearm
	float wristUp = -1.0f;        // hud_wrist_up
	float wristOut = 2.0f;        // hud_wrist_out
	float wristSize = 3.8f;       // hud_wrist_size: width
	float wristShowAngle = 35.0f; // hud_wrist_show_angle
	float wristTilt = 30.0f;      // hud_wrist_tilt: from the palm side towards
								  // the underside of the wrist, degrees
};

// A game timer whose units are not known yet (breath, poison): its resting
// value is learned, and it counts as "active" while away from it.
struct HudTimer
{
	bool have = false;
	float idle = 0.0f, last = 0.0f;
	DWORD sameSince = 0;
	bool active = false;
	void Update( float v )
	{
		const DWORD now = GetTickCount();
		if ( !have )
		{
			have = true;
			idle = last = v;
			sameSince = now;
		}
		if ( v != last )
			sameSince = now;
		else if ( now - sameSince > 3000 )
			idle = v;
		last = v;
		const float tol = 0.01f * ( fabsf( idle ) > 1.0f ? fabsf( idle ) : 1.0f );
		active = fabsf( v - idle ) > tol;
	}
	// Countdown from the resting value if it goes down; full otherwise, until
	// the log says what it is.
	float Fraction() const
	{
		if ( last < idle && idle > 0.0f )
			return last / idle;
		return 1.0f;
	}
};

class HudPanel
{
public:
	void SetUI( VRMenuUI* ui ) { m_ui = ui; }
	HudSettings& Settings() { return m_settings; }
	const HudSettings& Settings() const { return m_settings; }
	void SetSettings( const HudSettings& s ) { m_settings = s; }

	// Once a frame: what to show and where the gun hand is (world).
	void Update( const HudReading& r, bool valid, const Vector& hand, const QAngle& gunAngles,
				 bool leftHanded )
	{
		m_reading = r;
		m_valid = valid && m_settings.mode != kHudVanilla;
		if ( !m_valid )
			return;
		Vector f, rt, u;
		AnglesToBasis( gunAngles, f, rt, u );
		// The palm faces the gun's left for a right hand, its right for a left.
		const float s = leftHanded ? 1.0f : -1.0f;
		m_normal = { rt.x * s, rt.y * s, rt.z * s };
		const HudSettings& hs = m_settings;
		m_centre = { hand.x + f.x * hs.forward + u.x * hs.up + m_normal.x * ( hs.out + m_lift ),
					 hand.y + f.y * hs.forward + u.y * hs.up + m_normal.y * ( hs.out + m_lift ),
					 hand.z + f.z * hs.forward + u.z * hs.up + m_normal.z * ( hs.out + m_lift ) };
		// Read along the forearm, its top towards the top of the gun. Seen from
		// the palm side a left hand's gun points right and a right hand's left,
		// so the text runs towards the fingers on a left hand and towards the
		// elbow on a right one (it was upside down there until 2.0.0's test).
		const float turn = leftHanded ? 1.0f : -1.0f;
		const Vector across = { f.x * turn, f.y * turn, f.z * turn };
		const Vector side = Cross( across, m_normal );
		const Vector up = { -side.x, -side.y, -side.z };
		const float hw = hs.width * 0.5f;
		const float hh = hw * (float)VRMenuUI::kHudH / (float)VRMenuUI::kHudW;
		const float sx[4] = { -1, 1, -1, 1 };
		const float sy[4] = { 1, 1, -1, -1 };
		for ( int i = 0; i < 4; ++i )
			m_corner[i] = { m_centre.x + across.x * hw * sx[i] + up.x * hh * sy[i],
							m_centre.y + across.y * hw * sx[i] + up.y * hh * sy[i],
							m_centre.z + across.z * hw * sx[i] + up.z * hh * sy[i] };
	}

	// A thicker cuff than Blade's (Viktor's coat) needs the panels further out.
	void SetLift( float units ) { m_lift = units; }

	// Once a frame: the off hand (world position and angles).
	void UpdateWrist( bool valid, const Vector& hand, const QAngle& handAngles, bool leftHanded )
	{
		m_wristValid = valid && m_settings.mode != kHudVanilla;
		if ( m_reading.breath > -1e8f )
			m_breath.Update( m_reading.breath );
		if ( m_reading.poison > -1e8f )
			m_poison.Update( m_reading.poison );
		// Their units are learned from this: twice a second while either moves.
		if ( ( m_breath.active || m_poison.active ) && GetTickCount() - m_timerLogMs > 500 )
		{
			m_timerLogMs = GetTickCount();
			Log( "hud: timers | breath %.3f (rest %.3f), poison %.3f (rest %.3f), poisoned %d, "
				 "health %d",
				 m_breath.last, m_breath.idle, m_poison.last, m_poison.idle, m_reading.poisoned,
				 m_reading.health );
		}
		if ( !m_wristValid )
			return;
		Vector f, rt, u;
		AnglesToBasis( handAngles, f, rt, u );
		// The off hand's palm faces the other way to the gun hand's.
		const float s = leftHanded ? -1.0f : 1.0f;
		const float t = m_settings.wristTilt * 0.0174533f;
		const float ct = cosf( t ), st = sinf( t );
		m_wNormal = { rt.x * s * ct - u.x * st, rt.y * s * ct - u.y * st,
					  rt.z * s * ct - u.z * st };
		// "Up" on the wrist: the palm-side normal turned a quarter, so the
		// sliders move along the wrist the same way for any tilt. The normal
		// is mirrored between the hands, so the turn has to be as well.
		Vector wu = Cross( m_wNormal, f );
		if ( !leftHanded )
			wu = { -wu.x, -wu.y, -wu.z };
		const HudSettings& hs = m_settings;
		m_wCentre = { hand.x + f.x * hs.wristForward + wu.x * hs.wristUp + m_wNormal.x * ( hs.wristOut + m_lift ),
					  hand.y + f.y * hs.wristForward + wu.y * hs.wristUp + m_wNormal.y * ( hs.wristOut + m_lift ),
					  hand.z + f.z * hs.wristForward + wu.z * hs.wristUp + m_wNormal.z * ( hs.wristOut + m_lift ) };
		// A quarter turn clockwise from the ammo panel's layout (first test):
		// the bars stand up along the forearm.
		const Vector side = Cross( f, m_wNormal );
		const Vector across = side;
		const Vector up = f;
		const float hw = hs.wristSize * 0.5f;
		const float hh = hw * (float)VRMenuUI::kWristH / (float)VRMenuUI::kWristW;
		const float sx[4] = { -1, 1, -1, 1 };
		const float sy[4] = { 1, 1, -1, -1 };
		for ( int i = 0; i < 4; ++i )
			m_wCorner[i] = { m_wCentre.x + across.x * hw * sx[i] + up.x * hh * sy[i],
							 m_wCentre.y + across.y * hw * sx[i] + up.y * hh * sy[i],
							 m_wCentre.z + across.z * hw * sx[i] + up.z * hh * sy[i] };
	}

	// With grenades on the belt the dots are not needed.
	// For a gamepad, which has no wrist to raise: the same panel at `centre`,
	// facing along `normal`. After UpdateWrist, which keeps the timers.
	void FaceWrist( const Vector& centre, const Vector& normal, const Vector& up, float scale )
	{
		if ( !m_wristValid )
			return;
		m_wNormal = normal;
		m_wCentre = centre;
		const Vector across = Cross( up, normal );
		const float hw = m_settings.wristSize * 0.5f * scale;
		const float hh = hw * (float)VRMenuUI::kWristH / (float)VRMenuUI::kWristW;
		const float sx[4] = { -1, 1, -1, 1 };
		const float sy[4] = { 1, 1, -1, -1 };
		for ( int i = 0; i < 4; ++i )
			m_wCorner[i] = { centre.x + across.x * hw * sx[i] + up.x * hh * sy[i],
							 centre.y + across.y * hw * sx[i] + up.y * hh * sy[i],
							 centre.z + across.z * hw * sx[i] + up.z * hh * sy[i] };
	}

	void SetBeltGrenades( bool on ) { m_beltGrenades = on; }

	// A magazine in the off hand: its count on a small label beside it, facing
	// you. Not in vanilla.
	// `top` is the way the magazine's top points (unit), if known: the label
	// shows only with the magazine held up roughly upright in front of you.
	// A full magazine of the gun in hand, for the bars.
	void SetClipMax( int n ) { m_clipMax = n; }

	void SetMagLabel( bool show, const Vector& at, int count, bool haveTop, const Vector& top )
	{
		m_magShow = show && count >= 0 && m_settings.mode != kHudVanilla;
		m_magAt = at;
		m_magCount = count;
		m_magHaveTop = haveTop;
		m_magTop = top;
		if ( !m_magShow )
			m_magAlpha = 0.0f;
	}

	void Draw( int eye )
	{
		if ( !m_ui )
			return;
		DrawMagLabel( eye );
		DrawWrist( eye );
		if ( !m_valid || m_settings.mode != kHudImmersive )
			return;
		IDirect3DDevice9* device = D3D9Device();
		const CViewSetup* vs = Stereo().OwnsViewSetup() ? Stereo().ViewSetup() : nullptr;
		if ( !device || !vs )
			return;
		m_eyeOrigin = Stereo().LifeEye( vs->origin );
		Vector ef, er, eu;
		AnglesToBasis( vs->angles, ef, er, eu );
		m_ef = ef;
		m_er = er;
		m_eu = eu;
		m_eye = eye;

		if ( eye == 0 )
		{
			// Facing: from the panel to the eye, against the panel's normal.
			Vector to = { m_eyeOrigin.x - m_centre.x, m_eyeOrigin.y - m_centre.y,
						  m_eyeOrigin.z - m_centre.z };
			const float l = sqrtf( to.x * to.x + to.y * to.y + to.z * to.z );
			const float c = l > 0.01f ? ( to.x * m_normal.x + to.y * m_normal.y +
										  to.z * m_normal.z ) / l
									  : 0.0f;
			const float ang = acosf( c < -1.0f ? -1.0f : ( c > 1.0f ? 1.0f : c ) ) * 57.29578f;
			// Faded in over a moment rather than snapping on.
			m_alpha = Approach( m_alpha, Ramp( m_settings.showAngle - ang, 10.0f ) );
			m_frameOk = false;
			if ( m_alpha > 0.01f )
			{
				HudAmmoView v;
				if ( m_settings.mode == kHudImmersive )
				{
					if ( m_reading.haveWeapon )
					{
						v.clip = m_reading.clip;
						v.reserve = m_reading.reserve;
					}
					if ( !m_beltGrenades )
						v.grenades = m_reading.grenades;
					v.clipMax = m_clipMax;
				}
				v.alt = m_reading.haveWeapon ? m_reading.alt : -1;
				if ( v.clip >= 0 || v.alt >= 0 || v.grenades >= 0 )
					m_frameOk = m_ui->HudFrame( device, v );
				if ( m_frameOk )
					++m_frames;
			}
		}
		if ( m_alpha <= 0.01f || !m_frameOk || !m_ui->HudTexture() )
			return;

		TexVertex q[4];
		const float uv[4][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 1 } };
		for ( int i = 0; i < 4; ++i )
		{
			float px, py, w;
			if ( !Project( m_corner[i], px, py, w ) )
				return;
			q[i] = { px - 0.5f, py - 0.5f, 0.5f, 1.0f / w, uv[i][0], uv[i][1] };
		}
		Submit( device, q, m_ui->HudTexture(), m_alpha );
	}

	void DrawWrist( int eye )
	{
		if ( !m_wristValid )
		{
			m_wAlpha = 0.0f;
			return;
		}
		IDirect3DDevice9* device = D3D9Device();
		const CViewSetup* vs = Stereo().OwnsViewSetup() ? Stereo().ViewSetup() : nullptr;
		if ( !device || !vs )
			return;
		m_eyeOrigin = Stereo().LifeEye( vs->origin );
		AnglesToBasis( vs->angles, m_ef, m_er, m_eu );
		m_eye = eye;
		if ( eye == 0 )
		{
			Vector to = { m_eyeOrigin.x - m_wCentre.x, m_eyeOrigin.y - m_wCentre.y,
						  m_eyeOrigin.z - m_wCentre.z };
			const float l = sqrtf( to.x * to.x + to.y * to.y + to.z * to.z );
			const float c = l > 0.01f ? ( to.x * m_wNormal.x + to.y * m_wNormal.y +
										  to.z * m_wNormal.z ) / l
									  : 0.0f;
			const float ang = acosf( Clamp1( c ) ) * 57.29578f;
			m_wAlpha = Approach( m_wAlpha, Ramp( m_settings.wristShowAngle - ang, 10.0f ) );
			m_wFrameOk = false;
			if ( m_wAlpha > 0.01f )
			{
				HudWristView v;
				v.health = m_reading.health;
				v.healthNumber = m_settings.mode != kHudHardcore;
				// Both timers are 0..1 of what is left, 1 at rest; air goes below
				// 0 while drowning (seen in the log, 2026-12-21).
				const float br = m_reading.breath, po = m_reading.poison;
				// The chassis has the tubes either way: air shows full at rest.
				if ( br > -1e8f )
					v.air = br > 0.0f ? ( br < 1.0f ? br : 1.0f ) : 0.0f;
				if ( m_reading.poisoned == 1 || ( po > -1e8f && po < 0.995f ) )
					v.mutagen = po > -1e8f ? ( po > 0.0f ? ( po < 1.0f ? po : 1.0f ) : 0.0f ) : 1.0f;
				if ( v.health >= 0 || v.air >= 0.0f || v.flashlight >= 0.0f || v.mutagen >= 0.0f )
					m_wFrameOk = m_ui->WristFrame( device, v );
			}
		}
		if ( m_wAlpha <= 0.01f || !m_wFrameOk || !m_ui->WristTexture() )
			return;
		TexVertex q[4];
		const float uv[4][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 1 } };
		for ( int i = 0; i < 4; ++i )
		{
			float px, py, w;
			if ( !Project( m_wCorner[i], px, py, w ) )
				return;
			q[i] = { px - 0.5f, py - 0.5f, 0.5f, 1.0f / w, uv[i][0], uv[i][1] };
		}
		Submit( device, q, m_ui->WristTexture(), m_wAlpha );
	}

	void DrawMagLabel( int eye )
	{
		if ( !m_magShow )
			return;
		IDirect3DDevice9* device = D3D9Device();
		const CViewSetup* vs = Stereo().OwnsViewSetup() ? Stereo().ViewSetup() : nullptr;
		if ( !device || !vs )
			return;
		m_eyeOrigin = Stereo().LifeEye( vs->origin );
		AnglesToBasis( vs->angles, m_ef, m_er, m_eu );
		m_eye = eye;
		if ( eye == 0 )
		{
			// Held up to look at: the top within ~40 degrees of straight up, and
			// the magazine within ~30 degrees of where you are looking.
			float target = 1.0f;
			if ( m_magHaveTop )
			{
				const float upAng = acosf( Clamp1( m_magTop.z ) ) * 57.29578f;
				target = Ramp( 55.0f - upAng, 15.0f );
			}
			Vector to = { m_magAt.x - m_eyeOrigin.x, m_magAt.y - m_eyeOrigin.y,
						  m_magAt.z - m_eyeOrigin.z };
			const float l = sqrtf( to.x * to.x + to.y * to.y + to.z * to.z );
			if ( l > 0.01f )
			{
				const float c = ( to.x * m_ef.x + to.y * m_ef.y + to.z * m_ef.z ) / l;
				const float viewAng = acosf( Clamp1( c ) ) * 57.29578f;
				const float v = Ramp( 40.0f - viewAng, 10.0f );
				target = target < v ? target : v;
			}
			m_magAlpha = Approach( m_magAlpha, target );
			if ( m_magAlpha > 0.01f )
				m_magOk = m_ui->MagLabelFrame( device, m_magCount, m_clipMax );
		}
		if ( m_magAlpha <= 0.01f || !m_magOk || !m_ui->MagTexture() )
			return;
		// Facing the eye, pulled a little towards it so the magazine does not
		// cover it.
		Vector to = { m_eyeOrigin.x - m_magAt.x, m_eyeOrigin.y - m_magAt.y,
					  m_eyeOrigin.z - m_magAt.z };
		const float l = sqrtf( to.x * to.x + to.y * to.y + to.z * to.z );
		if ( l < 1.0f )
			return;
		const float pull = 2.0f / l;
		const Vector c = { m_magAt.x + to.x * pull, m_magAt.y + to.y * pull,
						   m_magAt.z + to.z * pull + 2.5f };
		// The art is nearly square: keep its shape.
		const float hw = 1.1f, hh = hw * (float)VRMenuUI::kMagH / (float)VRMenuUI::kMagW;
		const float sx[4] = { -1, 1, -1, 1 };
		const float sy[4] = { 1, 1, -1, -1 };
		const float uv[4][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 1 } };
		TexVertex q[4];
		for ( int i = 0; i < 4; ++i )
		{
			const Vector p = { c.x + m_er.x * hw * sx[i] + m_eu.x * hh * sy[i],
							   c.y + m_er.y * hw * sx[i] + m_eu.y * hh * sy[i],
							   c.z + m_er.z * hw * sx[i] + m_eu.z * hh * sy[i] };
			float px, py, w;
			if ( !Project( p, px, py, w ) )
				return;
			q[i] = { px - 0.5f, py - 0.5f, 0.5f, 1.0f / w, uv[i][0], uv[i][1] };
		}
		Submit( device, q, m_ui->MagTexture(), m_magAlpha );
	}

	void LogState() const
	{
		static const char* names[] = { "vanilla", "immersive", "hardcore" };
		const int m = ( m_settings.mode >= 0 && m_settings.mode <= 2 ) ? m_settings.mode : 0;
		Log( "hud: %s | health %d, flashlight %.1f, weapon %s %d / %d, alt %d, grenades %d | ammo "
			 "panel: %u frame(s), %u eye draw(s), %u failed",
			 names[m], m_reading.health, m_reading.flashlight, m_reading.haveWeapon ? "yes" : "no",
			 m_reading.clip, m_reading.reserve, m_reading.alt, m_reading.grenades, m_frames,
			 m_draws, m_failed );
		Log( "hud: wrist | breath %.3f (rest %.3f, %s), poison %.3f (rest %.3f, %s), poisoned %d, "
			 "panel alpha %.2f",
			 m_breath.last, m_breath.idle, m_breath.active ? "ACTIVE" : "resting", m_poison.last,
			 m_poison.idle, m_poison.active ? "ACTIVE" : "resting", m_reading.poisoned, m_wAlpha );
	}

private:
	struct TexVertex
	{
		float x, y, z, rhw;
		float u, v;
	};

	static float Clamp1( float c ) { return c < -1.0f ? -1.0f : ( c > 1.0f ? 1.0f : c ); }
	// 0 at x <= 0, 1 at x >= span.
	static float Ramp( float x, float span )
	{
		const float a = x / span;
		return a < 0.0f ? 0.0f : ( a > 1.0f ? 1.0f : a );
	}
	// Towards `target` at most a full fade per kFadeSeconds, once per frame
	// (eye 0).
	static constexpr float kFadeSeconds = 0.2f;
	float Approach( float cur, float target )
	{
		LARGE_INTEGER f, c;
		QueryPerformanceFrequency( &f );
		QueryPerformanceCounter( &c );
		float dt = m_lastTick ? (float)( c.QuadPart - m_lastTick ) / (float)f.QuadPart : 0.0f;
		m_lastTick = c.QuadPart;
		// Two callers a frame share the clock: keep the larger of the two.
		if ( dt < 0.001f )
			dt = m_lastDt;
		else
			m_lastDt = dt > 0.1f ? 0.1f : dt;
		const float step = m_lastDt / kFadeSeconds;
		if ( target > cur )
			return cur + step < target ? cur + step : target;
		return cur - step > target ? cur - step : target;
	}

	static Vector Cross( const Vector& a, const Vector& b )
	{
		return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
	}

	bool Project( const Vector& w, float& px, float& py, float& depth ) const
	{
		const Vector c = { w.x - m_eyeOrigin.x, w.y - m_eyeOrigin.y, w.z - m_eyeOrigin.z };
		const float fwd = c.x * m_ef.x + c.y * m_ef.y + c.z * m_ef.z;
		const float right = c.x * m_er.x + c.y * m_er.y + c.z * m_er.z;
		const float up = c.x * m_eu.x + c.y * m_eu.y + c.z * m_eu.z;
		if ( fwd < 1.0f )
			return false;
		depth = fwd;
		return Stereo().ProjectTangentToBackbuffer( right / fwd, up / fwd, m_eye, px, py );
	}

	void Submit( IDirect3DDevice9* device, const TexVertex* quad, IDirect3DTexture9* tex,
				 float alpha )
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
			device->SetTextureStageState( 1, D3DTSS_COLOROP, D3DTOP_DISABLE );
			device->SetTextureStageState( 1, D3DTSS_ALPHAOP, D3DTOP_DISABLE );
			// Premultiplied, faded as a whole by the texture factor.
			const DWORD a = (DWORD)( alpha * 255.0f + 0.5f );
			device->SetRenderState( D3DRS_TEXTUREFACTOR, D3DCOLOR_ARGB( a, a, a, a ) );
			device->SetRenderState( D3DRS_SRCBLEND, D3DBLEND_ONE );
			device->SetRenderState( D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA );
			device->SetFVF( D3DFVF_XYZRHW | D3DFVF_TEX1 );
			device->SetTexture( 0, tex );
			device->SetTextureStageState( 0, D3DTSS_TEXCOORDINDEX, 0 );
			device->SetTextureStageState( 0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE );
			device->SetTextureStageState( 0, D3DTSS_COLOROP, D3DTOP_MODULATE );
			device->SetTextureStageState( 0, D3DTSS_COLORARG1, D3DTA_TEXTURE );
			device->SetTextureStageState( 0, D3DTSS_COLORARG2, D3DTA_TFACTOR );
			device->SetTextureStageState( 0, D3DTSS_ALPHAOP, D3DTOP_MODULATE );
			device->SetTextureStageState( 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE );
			device->SetTextureStageState( 0, D3DTSS_ALPHAARG2, D3DTA_TFACTOR );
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

	VRMenuUI* m_ui = nullptr;
	HudSettings m_settings;
	HudReading m_reading;
	bool m_valid = false;
	bool m_frameOk = false;
	bool m_beltGrenades = false;
	float m_lift = 0.0f;
	bool m_wristValid = false, m_wFrameOk = false;
	float m_wAlpha = 0.0f;
	Vector m_wNormal = { 0, 0, 0 }, m_wCentre = { 0, 0, 0 };
	Vector m_wCorner[4];
	HudTimer m_breath, m_poison;
	DWORD m_timerLogMs = 0;
	int m_clipMax = -1;
	bool m_magShow = false, m_magOk = false, m_magHaveTop = false;
	Vector m_magTop = { 0, 0, 1 };
	float m_magAlpha = 0.0f;
	LONGLONG m_lastTick = 0;
	float m_lastDt = 0.011f;
	Vector m_magAt = { 0, 0, 0 };
	int m_magCount = -1;
	float m_alpha = 0.0f;
	Vector m_normal = { 0, 0, 0 }, m_centre = { 0, 0, 0 };
	Vector m_corner[4];
	Vector m_eyeOrigin = { 0, 0, 0 }, m_ef = { 1, 0, 0 }, m_er = { 0, -1, 0 }, m_eu = { 0, 0, 1 };
	int m_eye = 0;
	unsigned int m_frames = 0, m_draws = 0, m_failed = 0;
};

} // namespace sinvr
