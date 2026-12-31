// Playing with a gamepad instead of motion controllers.
//
// Everything downstream -- the aim, the gun, the laser, the HUD, the body, the
// menus -- asks one IVRBackend for two hands and a set of buttons. So a pad is
// a backend too: this wraps the real one, passes everything through, and while
// the pad is in use answers "where is the gun hand" with a hand held in front of
// the headset, pointing at whatever the player is looking at.
//
// Motion controllers stay the default. With input_device = auto the pad takes
// over when one of its buttons or sticks is used, and the controllers take over
// again when one of theirs is.
//
// XInput is loaded by name and called from one worker thread: asking about an
// empty slot can take milliseconds, which a frame does not have.
//
// A PS4 pad is read directly as well (ds4_pad.h), and both count as one pad: if
// Steam Input also shows it as an Xbox pad, the two say the same. Its gyro moves
// the gun off the look, by a limited angle: fine aim on top of the head's.
#pragma once

#include <windows.h>
#include <math.h>
#include <string.h>

#include "ds4_pad.h"
#include "../vr/vr_backend.h"
#include "../vr_camera.h"
#include "../../common/log.h"

namespace sinvr {

enum InputDevice
{
	kInputAuto = 0,
	kInputMotion,
	kInputGamepad,
};

enum PadButton
{
	kPadA = 0, kPadB, kPadX, kPadY, kPadLB, kPadRB, kPadLT, kPadRT, kPadLS, kPadRS,
	kPadUp, kPadDown, kPadLeft, kPadRight, kPadBack, kPadStart,
	kPadButtons
};

enum PadAction
{
	kActNone = 0, kActJump, kActMelee, kActReload, kActUse, kActGrenade, kActAttack, kActAttack2,
	kActCrouch, kActZoom, kActRadio, kActFlashlight, kActNext, kActPrev, kActSelect, kActMenu,
	kActInspect, kActPistol, kActRifle, kActShotgun, kActView,
	kActCount
};

// What the pad's buttons mean right now.
enum PadContext
{
	kPadGame = 0,
	kPadGameMenu,   // the main menu, the pause menu or one of the game's windows
	kPadVrMenu,     // the mod's own settings panel
};

enum GyroMode
{
	kGyroOff = 0,
	kGyroAiming,    // while the sights are up
	kGyroAlways,
};

struct GamepadSettings
{
	int gyro = kGyroAiming;         // gamepad_gyro
	float gyroSpeed = 1.5f;         // gamepad_gyro_speed: gun degrees for one of the pad's
	float gyroRange = 60.0f;        // gamepad_gyro_range: furthest off the look, degrees
	float gyroMove = 0.6f;          // gamepad_gyro_move: how much the hand swings with it, 0..1
	int device = kInputAuto;        // input_device
	bool crouchToggle = true;       // gamepad_crouch_toggle: pressed, not held
	bool zoomToggle = false;        // gamepad_zoom_toggle
	bool animations = true;         // gamepad_animations: the game's reload and melee
	int aimEye = 0;                 // gamepad_aim_eye: 0 the gun hand's side, 1 left, 2 right
	float deadzone = 0.24f;         // gamepad_deadzone
	float rumble = 1.0f;            // gamepad_rumble
	float gunForward = 13.0f;       // where the gun hand is held, units from the eyes
	float gunSide = 5.5f;
	float gunDown = 8.0f;
	// The hand-to-gun and hand-to-pointer tilts everything downstream adds.
	float gunPitch = 0.0f, gunYaw = 0.0f;
	float menuPitch = 58.0f, menuYaw = 0.0f;
	unsigned char action[kPadButtons] = {};
};

class GamepadBackend : public IVRBackend
{
public:
	void Attach( IVRBackend* inner )
	{
		m_inner = inner;
		if ( !m_thread )
			m_thread = CreateThread( nullptr, 0, &PollThread, this, 0, nullptr );
		m_ds4.Start();
	}

	void SetSettings( const GamepadSettings& s ) { m_settings = s; }
	const GamepadSettings& Settings() const { return m_settings; }

	static int ActionFromName( const char* s, int fallback )
	{
		static const char* const names[kActCount] = {
			"none", "jump", "melee", "reload", "use", "grenade", "attack", "attack2",
			"crouch", "zoom", "radio", "flashlight", "next", "prev", "select", "menu",
			"inspect", "pistol", "rifle", "shotgun", "view" };
		for ( int i = 0; s && i < kActCount; ++i )
			if ( !_stricmp( s, names[i] ) )
				return i;
		LogWarn( "gamepad: \"%s\" is not an action; using \"%s\"", s ? s : "", names[fallback] );
		return fallback;
	}

	// The pad is what the player is holding.
	bool Active() const { return m_active; }

	// Before Update, once a frame. `armed`: there is a gun to hold up.
	void SetContext( PadContext c, bool armed )
	{
		m_armed = armed;
		if ( c == m_context )
			return;
		m_context = c;
		m_swallow = m_down;   // the press that got us here is not also a jump
	}

	// How far away the thing being looked at is, in world units, and what turns
	// the gun's real shot onto it (the bore's own error, measured by the caller).
	void SetAim( float distance, float trimPitch, float trimYaw )
	{
		m_aimDistance = distance;
		m_trimPitch = trimPitch;
		m_trimYaw = trimYaw;
	}

	// The gun's rear sight from the hand, along the gun (forward, right, up), and
	// how far in front of the eye it is held to aim.
	void SetSight( bool valid, const Vector& s, float relief )
	{
		m_sightValid = valid;
		m_sight = s;
		m_relief = relief;
	}
	// The gun has a magazine that can be taken out, and which way the top of the
	// one in the off hand points, in that hand's own frame.
	void SetMagazine( bool has ) { m_hasMag = has; }
	void SetMagTop( const Vector& t ) { m_magTop = t; }

	// How far the gyro holds the gun off the look (pitch down, yaw left, degrees).
	float GyroPitch() const { return m_active && m_context == kPadGame ? m_gyroPitch : 0.0f; }
	float GyroYaw() const { return m_active && m_context == kPadGame ? m_gyroYaw : 0.0f; }

	// The gun is where BuildHands put it, trim and all: not so in a menu.
	bool HoldsGun() const { return m_active && m_armed && m_context == kPadGame; }
	bool MagOut() const { return m_active && m_mag > 0.12f; }
	bool Inspecting() const { return m_active && m_inspect > 0.0f; }
	bool Aiming() const { return m_active && m_aim > 0.0f; }

	void LogState() const
	{
		static const char* const devices[] = { "auto", "motion", "gamepad" };
		Log( "gamepad: input_device = %s | %s%s | %s | %u switch(es) to it | aim %.0f units, trim "
			 "%.1f %.1f",
			 devices[m_settings.device < 0 || m_settings.device > 2 ? 0 : m_settings.device],
			 m_noXInput ? "NO XINPUT on this PC" : m_connected ? "pad connected" : "no pad found",
			 m_dll, m_active ? "IN USE" : "motion controllers in use", m_switches, m_aimDistance,
			 m_trimPitch, m_trimYaw );
		m_ds4.LogState();
		if ( m_active && m_settings.gyro != kGyroOff )
			Log( "gamepad: gyro %s, %.1fx, within %.0f deg | now %.1f down %.1f left",
				 m_settings.gyro == kGyroAlways ? "always" : "while aiming", m_settings.gyroSpeed,
				 m_settings.gyroRange, m_gyroPitch, m_gyroYaw );
		if ( m_active )
			Log( "gamepad: sight %s %.1f %.1f %.1f from the hand, held %.0f from the eye | "
				 "aim %.2f, inspect %.2f, magazine %.2f (top %.2f %.2f %.2f in the hand)",
				 m_sightValid ? "measured" : "NOT MEASURED", m_sight.x, m_sight.y, m_sight.z,
				 m_relief, m_aim, m_inspect, m_mag, m_magTop.x, m_magTop.y, m_magTop.z );
	}

	// ---- WHAT THE PAD ANSWERS ------------------------------------------------------

	bool Update() override
	{
		const bool ok = m_inner->Update();

		AcquireSRWLockExclusive( &m_lock );
		if ( m_rumbling && (int)( GetTickCount() - m_rumbleUntil ) >= 0 )
		{
			m_rumbling = false;
			m_rumbleLow = m_rumbleHigh = 0;
		}
		if ( !m_rumbling )
			m_ds4.Rumble( 0, 0 );
		Raw raw = m_raw;
		unsigned int tapped = m_tapped;
		m_tapped = 0;
		ReleaseSRWLockExclusive( &m_lock );
		unsigned int tap4 = 0;
		float left = 0.0f, lift = 0.0f;
		const Ds4State d4 = m_ds4.Read( tap4, left, lift );
		if ( d4.valid )
		{
			raw.connected = true;
			raw.buttons |= FromDs4( d4.buttons );
			Larger( raw.lx, raw.ly, d4.lx, d4.ly );
			Larger( raw.rx, raw.ry, d4.rx, d4.ry );
		}
		tapped |= FromDs4( tap4 );
		m_connected = raw.connected;

		// A tap shorter than a frame still counts for one.
		const unsigned int down = raw.connected ? ( raw.buttons | tapped ) : 0u;
		const unsigned int pressed = down & ~m_down;
		m_down = down;
		float lx = 0, ly = 0, rx = 0, ry = 0;
		if ( raw.connected )
		{
			Stick( raw.lx, raw.ly, lx, ly );
			Stick( raw.rx, raw.ry, rx, ry );
		}

		Choose( raw.connected, pressed != 0 || lx * lx + ly * ly > 0.16f || rx * rx + ry * ry > 0.16f );
		if ( !m_active )
		{
			m_crouch = m_zoom = m_wantInspect = m_wantMag = false;
			m_aim = m_inspect = m_mag = 0.0f;
			m_gyroPitch = m_gyroYaw = 0.0f;
			m_gyroMs = 0;
			m_lastMs = 0;
			return ok;
		}
		m_swallow &= down;
		BuildInput( down & ~m_swallow, pressed & ~m_swallow, lx, ly, rx, ry );
		Gyro( left, lift, ( ( d4.buttons | tap4 ) & kDs4Touch ) != 0 );
		BuildHands();
		return ok;
	}

	const VRInputState& Input() const override { return m_active ? m_input : m_inner->Input(); }
	const ControllerPose& WeaponHand() const override { return m_puppet ? m_puppetGun : RealWeaponHand(); }
	const ControllerPose& OffHand() const override { return m_puppet ? m_puppetOff : RealOffHand(); }
	const ControllerPose& RealWeaponHand() const override { return m_active ? m_gun : m_inner->WeaponHand(); }
	const ControllerPose& RealOffHand() const override { return m_active ? m_off : m_inner->OffHand(); }
	// Hands held for an animated character (third_person.h), room space.
	void SetPuppetHands( const ControllerPose& gun, const ControllerPose& off )
	{
		m_puppetGun = gun;
		m_puppetOff = off;
		m_puppet = true;
	}
	void ClearPuppetHands() { m_puppet = false; }
	bool PuppetHands() const { return m_puppet; }
	const ControllerPose& Controller( int hand ) const override
	{
		if ( !m_active )
			return m_inner->Controller( hand );
		return hand == ( IsLeftHanded() ? kHandLeft : kHandRight ) ? m_gun : m_off;
	}
	bool Vibrate( int hand, float seconds, float frequency, float amplitude ) override
	{
		if ( !m_active )
			return m_inner->Vibrate( hand, seconds, frequency, amplitude );
		float a = amplitude * m_settings.rumble;
		a = a < 0.0f ? 0.0f : a > 1.0f ? 1.0f : a;
		// The pad's left motor is the slow heavy one. Both take a moment to spin
		// up, so a tick meant for a controller's coil is stretched to be felt.
		const DWORD ms = (DWORD)( ( seconds < 0.07f ? 0.07f : seconds ) * 1000.0f );
		AcquireSRWLockExclusive( &m_lock );
		const WORD v = (WORD)( a * 65535.0f );
		if ( frequency < 140.0f )
			m_rumbleLow = v > m_rumbleLow ? v : m_rumbleLow;
		else
			m_rumbleHigh = v > m_rumbleHigh ? v : m_rumbleHigh;
		const DWORD until = GetTickCount() + ms;
		if ( !m_rumbling || (int)( until - m_rumbleUntil ) > 0 )
			m_rumbleUntil = until;
		m_rumbling = true;
		m_ds4.Rumble( m_rumbleLow, m_rumbleHigh );
		ReleaseSRWLockExclusive( &m_lock );
		return true;
	}
	bool HapticsBound() const override { return m_active || m_inner->HapticsBound(); }
	bool FingerCurl( int hand, float curl[5] ) const override
	{
		if ( !m_active )
			return m_inner->FingerCurl( hand, curl );
		for ( int i = 0; i < 5; ++i )
			curl[i] = 0.35f;   // a hand at rest
		return true;
	}

	// ---- PASSED THROUGH ------------------------------------------------------------

	bool Init( const VRBackendSettings& s ) override { return m_inner->Init( s ); }
	void Shutdown() override { m_inner->Shutdown(); }
	const HmdPose& Hmd() const override { return m_inner->Hmd(); }
	bool IsLeftHanded() const override { return m_inner->IsLeftHanded(); }
	bool ThumbsticksSwapped() const override { return m_inner->ThumbsticksSwapped(); }
	bool StickClicksSwapped() const override { return m_inner->StickClicksSwapped(); }
	const char* StickClickName( int hand ) const override { return m_inner->StickClickName( hand ); }
	bool IsReady() const override { return m_inner->IsReady(); }
	const char* Name() const override { return m_inner->Name(); }
	bool CanSubmit() const override { return m_inner->CanSubmit(); }
	bool BeginFrame() override { return m_inner->BeginFrame(); }
	void PreSubmit() override { m_inner->PreSubmit(); }
	void PostSubmit() override { m_inner->PostSubmit(); }
	bool SubmitBothEyes( const VulkanTextureDesc& t ) override { return m_inner->SubmitBothEyes( t ); }
	const EyeParams& GetEyeParams( int eye ) const override { return m_inner->GetEyeParams( eye ); }
	void RecommendedRenderTargetSize( unsigned int& w, unsigned int& h ) const override
	{
		m_inner->RecommendedRenderTargetSize( w, h );
	}
	bool SubmitEye( int eye, const VulkanTextureDesc& t, const EyeBounds& b ) override
	{
		return m_inner->SubmitEye( eye, t, b );
	}
	bool WantsSurfaces() const override { return m_inner->WantsSurfaces(); }
	void PrepareDevice( IDirect3DVR9Mirror* m, IDirect3DDevice9* d ) override { m_inner->PrepareDevice( m, d ); }
	bool SubmitSurfaces( IDirect3DSurface9* const s[2], const EyeBounds b[2] ) override
	{
		return m_inner->SubmitSurfaces( s, b );
	}
	bool SubmitPaused() const override { return m_inner->SubmitPaused(); }
	unsigned int HeadsetPutOnCount() const override { return m_inner->HeadsetPutOnCount(); }
	bool CheckOutputDevice( const VulkanTextureDesc& t ) override { return m_inner->CheckOutputDevice( t ); }
	void LogSubmitSafety() override { m_inner->LogSubmitSafety(); }
	unsigned long LastFaultTickMs() const override { return m_inner->LastFaultTickMs(); }
	const char* LastFaultWhere() const override { return m_inner->LastFaultWhere(); }
	const char* LastError() const override { return m_inner->LastError(); }
	void SetUseCompositorPoses( bool on ) override { m_inner->SetUseCompositorPoses( on ); }
	bool HavePoses() const override { return m_inner->HavePoses(); }
	void PredictionStats( float& mn, float& mx, float& avg ) const override
	{
		m_inner->PredictionStats( mn, mx, avg );
	}

private:
	// XInput's own layouts, so its header and import library are not needed.
	struct XPad
	{
		WORD buttons;
		BYTE lt, rt;
		SHORT lx, ly, rx, ry;
	};
	struct XState
	{
		DWORD packet;
		XPad pad;
	};
	struct XVibration
	{
		WORD low, high;
	};
	using GetStateFn = DWORD( WINAPI* )( DWORD, XState* );
	using SetStateFn = DWORD( WINAPI* )( DWORD, XVibration* );

	struct Raw
	{
		bool connected = false;
		unsigned int buttons = 0;   // 1 << PadButton
		float lx = 0, ly = 0, rx = 0, ry = 0;
	};

	static unsigned int Buttons( const XPad& p )
	{
		static const WORD bit[kPadButtons] = {
			0x1000, 0x2000, 0x4000, 0x8000,   // A B X Y
			0x0100, 0x0200, 0, 0,             // LB RB, the triggers below
			0x0040, 0x0080,                   // LS RS
			0x0001, 0x0002, 0x0004, 0x0008,   // up down left right
			0x0020, 0x0010 };                 // back start
		unsigned int out = 0;
		for ( int i = 0; i < kPadButtons; ++i )
			if ( p.buttons & bit[i] )
				out |= 1u << i;
		if ( p.lt > 60 )
			out |= 1u << kPadLT;
		if ( p.rt > 60 )
			out |= 1u << kPadRT;
		return out;
	}

	static unsigned int FromDs4( unsigned int b )
	{
		static const unsigned int bit[kPadButtons] = {
			kDs4Cross, kDs4Circle, kDs4Square, kDs4Triangle, kDs4L1, kDs4R1, kDs4L2, kDs4R2,
			kDs4L3, kDs4R3, kDs4Up, kDs4Down, kDs4Left, kDs4Right, kDs4Share, kDs4Options };
		unsigned int out = 0;
		for ( int i = 0; i < kPadButtons; ++i )
			if ( b & bit[i] )
				out |= 1u << i;
		return out;
	}
	static void Larger( float& x, float& y, float x2, float y2 )
	{
		if ( x2 * x2 + y2 * y2 > x * x + y * y )
		{
			x = x2;
			y = y2;
		}
	}

	// The pad's turning since last frame, onto the gun. `home`: put it back on the
	// look (the touchpad's click).
	void Gyro( float left, float lift, bool home )
	{
		const HmdPose& h = m_inner->Hmd();
		const DWORD now = GetTickCount() | 1;
		float dt = m_gyroMs ? ( now - m_gyroMs ) * 0.001f : 0.0f;
		dt = dt > 0.1f ? 0.1f : dt;
		const float headTurn = m_gyroMs && h.valid ? NormalizeAngle( h.angles.y - m_gyroHeadYaw ) : 0.0f;
		m_gyroHeadYaw = h.angles.y;
		m_gyroMs = now;
		const bool on = m_context == kPadGame && m_armed && m_settings.gyro != kGyroOff &&
						( m_settings.gyro == kGyroAlways || m_zoom );
		if ( home )
			m_gyroHomeMs = now;
		if ( m_gyroHomeMs && now - m_gyroHomeMs > 250 )
			m_gyroPitch = m_gyroYaw = 0.0f, m_gyroHomeMs = 0;   // all the way
		if ( !on || m_gyroHomeMs )
		{
			const float k = expf( -dt / 0.05f );
			m_gyroPitch *= k;
			m_gyroYaw *= k;
			return;
		}
		if ( m_wantInspect || m_inspect > 0.0f )
			return;
		// Turning in a chair turns the head and the pad together, and the look has
		// that already: only what the pad does beyond it counts.
		if ( left * headTurn > 0.0f )
		{
			const float both = fabsf( headTurn ) < fabsf( left ) ? fabsf( headTurn ) : fabsf( left );
			left -= left > 0.0f ? both : -both;
		}
		m_gyroYaw += left * m_settings.gyroSpeed;
		m_gyroPitch -= lift * m_settings.gyroSpeed;
		const float n = sqrtf( m_gyroYaw * m_gyroYaw + m_gyroPitch * m_gyroPitch );
		if ( n > m_settings.gyroRange && n > 0.001f )
		{
			m_gyroYaw *= m_settings.gyroRange / n;
			m_gyroPitch *= m_settings.gyroRange / n;
		}
	}

	static DWORD WINAPI PollThread( LPVOID self )
	{
		static_cast<GamepadBackend*>( self )->Poll();
		return 0;
	}

	void Poll()
	{
		static const char* const dlls[] = { "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll" };
		GetStateFn get = nullptr;
		SetStateFn set = nullptr;
		for ( const char* name : dlls )
		{
			const HMODULE m = LoadLibraryA( name );
			get = m ? (GetStateFn)GetProcAddress( m, "XInputGetState" ) : nullptr;
			set = m ? (SetStateFn)GetProcAddress( m, "XInputSetState" ) : nullptr;
			if ( get )
			{
				_snprintf_s( m_dll, _TRUNCATE, " (%s)", name );
				break;
			}
		}
		if ( !get )
		{
			m_noXInput = true;
			LogWarn( "gamepad: no XInput library on this PC -- only PS4 pads are available" );
			return;
		}
		int slot = -1;
		XVibration sent = { 0, 0 };
		for ( ;; )
		{
			XState st = {};
			if ( slot < 0 )
			{
				for ( int i = 0; i < 4 && slot < 0; ++i )
					if ( get( i, &st ) == ERROR_SUCCESS )
						slot = i;
				if ( slot < 0 )
				{
					Sleep( 1500 );
					continue;
				}
				sent = { 0, 0 };
				Log( "gamepad: found one in slot %d", slot + 1 );
			}
			else if ( get( slot, &st ) != ERROR_SUCCESS )
			{
				Log( "gamepad: disconnected" );
				slot = -1;
				AcquireSRWLockExclusive( &m_lock );
				m_raw = Raw();
				m_tapped = 0;
				ReleaseSRWLockExclusive( &m_lock );
				continue;
			}
			Raw r;
			r.connected = true;
			r.buttons = Buttons( st.pad );
			r.lx = st.pad.lx / 32767.0f;
			r.ly = st.pad.ly / 32767.0f;
			r.rx = st.pad.rx / 32767.0f;
			r.ry = st.pad.ry / 32767.0f;

			AcquireSRWLockExclusive( &m_lock );
			m_tapped |= r.buttons & ~m_raw.buttons;
			m_raw = r;
			if ( m_rumbling && (int)( GetTickCount() - m_rumbleUntil ) >= 0 )
			{
				m_rumbling = false;
				m_rumbleLow = m_rumbleHigh = 0;
			}
			const XVibration want = { m_rumbleLow, m_rumbleHigh };
			ReleaseSRWLockExclusive( &m_lock );
			if ( set && ( want.low != sent.low || want.high != sent.high ) )
			{
				sent = want;
				XVibration v = want;
				set( slot, &v );
			}
			Sleep( 6 );
		}
	}

	// A round deadzone, and the full range outside it.
	void Stick( float x, float y, float& ox, float& oy ) const
	{
		const float l = sqrtf( x * x + y * y ), dz = m_settings.deadzone;
		if ( l <= dz || dz >= 0.95f )
			return;
		float k = ( l - dz ) / ( 1.0f - dz );
		k = ( k > 1.0f ? 1.0f : k ) / l;
		ox = x * k;
		oy = y * k;
	}

	void Choose( bool connected, bool padUsed )
	{
		bool want = m_active && connected;
		if ( m_settings.device == kInputMotion )
			want = false;
		else if ( m_settings.device == kInputGamepad )
			want = connected;
		else if ( connected && padUsed )
			want = true;
		else if ( want )
		{
			const VRInputState& in = m_inner->Input();
			if ( in.valid && ( in.weaponTrigger || in.offTrigger || in.weaponGrip || in.offHandGrip ||
							   in.jump || in.use || in.reload || in.menu || in.recenter ||
							   fabsf( in.moveX ) + fabsf( in.moveY ) > 0.5f ||
							   fabsf( in.turnX ) + fabsf( in.turnY ) > 0.5f ) )
				want = false;
		}
		if ( want == m_active )
			return;
		m_active = want;
		m_switches += want ? 1 : 0;
		m_swallow = 0;
		Log( "gamepad: now playing with %s", want ? "the GAMEPAD" : "the MOTION CONTROLLERS" );
	}

	bool Has( unsigned int bits, int action ) const
	{
		for ( int i = 0; i < kPadButtons; ++i )
			if ( ( bits & ( 1u << i ) ) && m_settings.action[i] == action )
				return true;
		return false;
	}

	void BuildInput( unsigned int down, unsigned int pressed, float lx, float ly, float rx, float ry )
	{
		VRInputState in;
		in.valid = true;
		in.pad = true;
		const auto Bit = []( int b ) { return 1u << b; };
		if ( m_context != kPadGame )
		{
			// Look at a button and press A; or step through them.
			in.attack = in.weaponTrigger = ( down & ( Bit( kPadA ) | Bit( kPadRT ) ) ) != 0;
			const bool back = ( pressed & ( Bit( kPadB ) | Bit( kPadStart ) ) ) != 0;
			if ( m_context == kPadVrMenu )
				in.moveClickPressed = back || ( pressed & Bit( kPadBack ) );
			else
				in.menu = back;
			in.vrMenu = false;
			m_wantInspect = m_wantMag = false;
			m_selectMs = m_selectTapMs = 0;
			in.turnY = fabsf( ry ) > fabsf( ly ) ? ry : ly;   // scrolls the settings panel
			const int stick = ly > 0.6f ? 1 : ly < -0.6f ? -1 : 0;
			if ( pressed & Bit( kPadUp ) )
				in.menuStep = -1;
			else if ( pressed & Bit( kPadDown ) )
				in.menuStep = 1;
			else if ( stick && stick != m_menuStick )
				in.menuStep = -stick;
			m_menuStick = stick;
			m_input = in;
			return;
		}
		in.moveX = lx;
		in.moveY = ly;
		in.turnX = rx;
		in.jump = Has( down, kActJump );
		in.use = Has( down, kActUse );
		in.grenade = Has( down, kActGrenade );
		in.melee = Has( down, kActMelee );
		in.radio = Has( down, kActRadio );
		if ( !m_settings.crouchToggle )
			m_crouch = Has( down, kActCrouch );
		else if ( Has( pressed, kActCrouch ) )
			m_crouch = !m_crouch;
		else if ( Has( pressed, kActJump ) )   // jumping stands you up
			m_crouch = false;
		if ( !m_settings.zoomToggle )
			m_zoom = Has( down, kActZoom );
		else if ( Has( pressed, kActZoom ) )
			m_zoom = !m_zoom;
		in.weaponPick = Has( pressed, kActPistol ) ? 1 : Has( pressed, kActRifle ) ? 2
						: Has( pressed, kActShotgun ) ? 3 : 0;
		in.weaponStep = Has( pressed, kActNext ) ? 1 : Has( pressed, kActPrev ) ? -1 : 0;

		// Looking the gun over: the same button again puts it back, and so does
		// doing anything with the gun.
		if ( Has( pressed, kActInspect ) )
			m_wantInspect = !m_wantInspect && m_armed;
		if ( !m_armed || m_zoom || in.melee || in.grenade || in.weaponPick || in.weaponStep ||
			 Has( pressed, kActAttack ) || Has( pressed, kActAttack2 ) )
			m_wantInspect = false;
		if ( !m_wantInspect )
			m_wantMag = false;
		else if ( Has( pressed, kActReload ) && m_hasMag )
			m_wantMag = !m_wantMag;
		const bool away = m_wantInspect || m_inspect > 0.15f || m_mag > 0.0f;
		// The reload press is the magazine's while the gun is held up, until let go.
		if ( away )
			m_reloadHeld = true;
		else if ( !Has( down, kActReload ) )
			m_reloadHeld = false;
		in.reload = Has( down, kActReload ) && !m_reloadHeld;
		// No shot until the gun is back on what the player looks at.
		in.weaponTrigger = in.attack = Has( down, kActAttack ) && !away;
		in.attack2 = Has( down, kActAttack2 ) && !away;

		// Select: twice for the settings panel, held to recentre.
		const DWORD now = GetTickCount() | 1;
		if ( Has( pressed, kActSelect ) )
		{
			if ( m_selectTapMs && now - m_selectTapMs < 450 )
			{
				in.vrMenu = true;
				m_selectTapMs = m_selectMs = 0;
			}
			else
				m_selectTapMs = m_selectMs = now;
		}
		else if ( !Has( down, kActSelect ) )
			m_selectMs = 0;
		else if ( m_selectMs && now - m_selectMs >= 700 )
		{
			in.recenter = true;
			m_selectMs = m_selectTapMs = 0;
		}
		in.crouch = m_crouch;
		in.zoom = m_zoom;
		in.flashlight = Has( pressed, kActFlashlight );
		in.view = Has( pressed, kActView );
		in.menu = Has( pressed, kActMenu );
		m_input = in;
	}

	// The hands, in the room, from the head.
	void BuildHands()
	{
		const HmdPose& h = m_inner->Hmd();
		m_gun = m_off = ControllerPose();
		if ( !h.valid )
			return;
		const float side = IsLeftHanded() ? -1.0f : 1.0f;
		const bool menu = m_context != kPadGame;
		Vector f, r, u;
		AnglesToBasis( QAngle{ h.angles.x, h.angles.y, 0.0f }, f, r, u );

		// The gun moves with the look, as if held up along it. Without one the
		// hand hangs lower, out of the view.
		float fwd = m_settings.gunForward, out = m_settings.gunSide, dn = m_settings.gunDown;
		if ( !menu && !m_armed )
		{
			fwd = 7.0f;
			out = 9.0f;
			dn = 22.0f;
		}
		const float dist = menu ? 80.0f : ( m_aimDistance > 40.0f ? m_aimDistance : 40.0f );
		m_gun.position = { h.position.x + f.x * fwd + r.x * out * side - u.x * dn,
						   h.position.y + f.y * fwd + r.y * out * side - u.y * dn,
						   h.position.z + f.z * fwd + r.z * out * side - u.z * dn };
		// The gyro swings the hand as well as turning it, about an elbow at the
		// player's side. The pad knows only how it is turned: where it is in the room
		// cannot be had from it, so this is the arm that would go with the turn.
		if ( !menu && m_armed && m_settings.gyroMove > 0.0f && ( m_gyroPitch != 0.0f || m_gyroYaw != 0.0f ) )
		{
			const float ef = -3.0f, eo = 7.0f, ed = 12.0f;   // forward, out, down from the eyes
			float sp = m_gyroPitch * m_settings.gyroMove, sy = m_gyroYaw * m_settings.gyroMove;
			const float n = sqrtf( sp * sp + sy * sy );
			if ( n > 45.0f )   // as far as a forearm goes
			{
				sp *= 45.0f / n;
				sy *= 45.0f / n;
			}
			Vector sf, sr, su;
			const float p = h.angles.x + sp;
			AnglesToBasis( QAngle{ p < -88.0f ? -88.0f : p > 88.0f ? 88.0f : p, h.angles.y + sy, 0.0f }, sf, sr, su );
			const Vector elbow = Along( h.position, f, ef, r, eo * side, u, -ed );
			m_gun.position = Along( elbow, sf, fwd - ef, sr, ( out - eo ) * side, su, ed - dn );
		}
		// At the point being looked at, not alongside the look; the gyro moves it.
		Vector tf = f;
		if ( !menu && ( m_gyroPitch != 0.0f || m_gyroYaw != 0.0f ) )
		{
			Vector tr, tu;
			float p = h.angles.x + m_gyroPitch;
			p = p < -88.0f ? -88.0f : p > 88.0f ? 88.0f : p;
			AnglesToBasis( QAngle{ p, h.angles.y + m_gyroYaw, 0.0f }, tf, tr, tu );
		}
		const Vector at = Along( h.position, tf, dist, r, 0.0f, u, 0.0f );
		const Vector d = { at.x - m_gun.position.x, at.y - m_gun.position.y, at.z - m_gun.position.z };
		QAngle aim = { -atan2f( d.z, sqrtf( d.x * d.x + d.y * d.y ) ) * 57.29578f,
					   atan2f( d.y, d.x ) * 57.29578f, 0.0f };
		if ( !menu )
		{
			aim.x += m_trimPitch;
			aim.y += m_trimYaw;
		}
		aim.x = aim.x < -88.0f ? -88.0f : aim.x > 88.0f ? 88.0f : aim.x;
		if ( !menu )
			aim = Raise( h, f, r, u, side, at, aim );
		m_gun.angles = Untilt( aim, menu ? m_settings.menuPitch : m_settings.gunPitch,
							   menu ? m_settings.menuYaw : m_settings.gunYaw );
		m_gun.valid = true;

		// The other hand rests at the player's side: turned with the look, but
		// not tilted by it.
		const float yr = h.angles.y * 0.0174532925f;
		const float fx = cosf( yr ), fy = sinf( yr );
		m_off.position = { h.position.x + fx * 1.0f - fy * 9.0f * side,
						   h.position.y + fy * 1.0f + fx * 9.0f * side, h.position.z - 25.0f };
		m_off.angles = { 40.0f, h.angles.y, 0.0f };
		m_off.valid = true;
		if ( !menu && m_mag > 0.0f )
			HoldMagazine( h, f, r, u, side );
		if ( menu )
			m_off = m_gun;   // menu_pointer_off_hand
	}

	static float Smooth( float t ) { return t * t * ( 3.0f - 2.0f * t ); }
	static float Toward( float v, bool on, float step )
	{
		v += on ? step : -step;
		return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
	}
	static float Mix( float a, float b, float t ) { return a + ( b - a ) * t; }
	static Vector Mix( const Vector& a, const Vector& b, float t )
	{
		return Vector{ Mix( a.x, b.x, t ), Mix( a.y, b.y, t ), Mix( a.z, b.z, t ) };
	}
	static Vector Along( const Vector& o, const Vector& f, float a, const Vector& r, float b,
						 const Vector& u, float c )
	{
		return Vector{ o.x + f.x * a + r.x * b + u.x * c, o.y + f.y * a + r.y * b + u.y * c,
					   o.z + f.z * a + r.z * b + u.z * c };
	}

	// The gun brought up to the eye (zoom), or across the chest to be looked at.
	// Moves m_gun.position; returns the gun's angles.
	QAngle Raise( const HmdPose& h, const Vector& f, const Vector& r, const Vector& u, float side,
				  const Vector& at, QAngle aim )
	{
		const DWORD now = GetTickCount();
		float dt = m_lastMs ? ( now - m_lastMs ) * 0.001f : 0.0f;
		m_lastMs = now;
		dt = dt > 0.1f ? 0.1f : dt;
		m_aim = Toward( m_aim, m_zoom && m_armed && m_sightValid, dt / 0.16f );
		m_inspect = Toward( m_inspect, m_wantInspect && m_armed, dt / 0.25f );
		m_mag = Toward( m_mag, m_wantMag && m_inspect > 0.9f, dt / 0.35f );

		if ( m_aim > 0.0f )
		{
			// The rear sight on the line from one eye to what is being looked at.
			// The eye's place follows a tilted head; the gun stays level.
			const int eye = m_settings.aimEye == 1 ? 0 : m_settings.aimEye == 2 ? 1
							: side < 0.0f ? 0 : 1;
			Vector hf, hr, hu;
			AnglesToBasis( h.angles, hf, hr, hu );
			float ipd = fabsf( m_inner->GetEyeParams( eye ).offsetRight );
			ipd = ipd < 0.5f || ipd > 2.0f ? 1.25f : ipd;
			const Vector e = Along( h.position, hf, 0.0f, hr, eye ? ipd : -ipd, hu, 0.0f );
			Vector l = { at.x - e.x, at.y - e.y, at.z - e.z };
			const float n = sqrtf( l.x * l.x + l.y * l.y + l.z * l.z );
			const Vector sight = Along( e, l, m_relief / ( n > 1.0f ? n : 1.0f ), r, 0.0f, u, 0.0f );
			// The gun points at the same spot from its new place, which moves the
			// sight a little, which moves the gun: a few rounds settle it, the
			// position last.
			QAngle a = aim;
			Vector p = m_gun.position;
			for ( int i = 0; ; ++i )
			{
				Vector gf, gr, gu;
				AnglesToBasis( a, gf, gr, gu );
				p = Along( sight, gf, -m_sight.x, gr, -m_sight.y, gu, -m_sight.z );
				if ( i == 6 )
					break;
				const Vector d = { at.x - p.x, at.y - p.y, at.z - p.z };
				a.x = -atan2f( d.z, sqrtf( d.x * d.x + d.y * d.y ) ) * 57.29578f + m_trimPitch;
				a.y = atan2f( d.y, d.x ) * 57.29578f + m_trimYaw;
				a.x = a.x < -88.0f ? -88.0f : a.x > 88.0f ? 88.0f : a.x;
			}
			const float t = Smooth( m_aim );
			m_gun.position = Mix( m_gun.position, p, t );
			aim.x = Mix( aim.x, a.x, t );
			aim.y += NormalizeAngle( a.y - aim.y ) * t;
		}
		if ( m_inspect > 0.0f )
		{
			// Across the view, its palm side -- where the ammo display is --
			// facing the player, the muzzle a little up and away.
			const float t = Smooth( m_inspect );
			const Vector across = { r.x * -side, r.y * -side, r.z * -side };
			Vector gf = Along( Vector{ 0, 0, 0 }, across, 0.93f, u, 0.26f, f, 0.26f );
			Vector gu = Along( Vector{ 0, 0, 0 }, across, -0.27f, u, 0.963f, f, 0.0f );
			// To the gun hand's side when the other one holds the magazine.
			const Vector p = Along( h.position, f, 17.0f, r, side * ( -3.0f + 7.0f * Smooth( m_mag ) ),
									u, 0.5f );
			Vector af, ar, au;
			AnglesToBasis( aim, af, ar, au );
			gf = Unit( Mix( af, gf, t ) );
			gu = Mix( au, gu, t );
			const float d = gf.x * gu.x + gf.y * gu.y + gf.z * gu.z;
			gu = Unit( Along( gu, gf, -d, gf, 0.0f, gf, 0.0f ) );
			m_gun.position = Mix( m_gun.position, p, t );
			aim = BasisToAngles( gf, gu );
		}
		return aim;
	}

	static Vector Unit( const Vector& v )
	{
		const float l = sqrtf( v.x * v.x + v.y * v.y + v.z * v.z );
		return l > 0.0001f ? Vector{ v.x / l, v.y / l, v.z / l } : Vector{ 1, 0, 0 };
	}

	// The off hand with the magazine: from the gun to in front of the player, and
	// turned so the magazine stands upright.
	void HoldMagazine( const HmdPose& h, const Vector& f, const Vector& r, const Vector& u, float side )
	{
		const float t = Smooth( m_mag );
		const Vector p = Along( h.position, f, 15.0f, r, -side * 5.0f, u, -4.0f );
		m_off.position = Mix( Along( m_gun.position, f, 0.0f, r, 0.0f, u, -4.0f ), p, t );
		Vector nf, nr, nu;
		AnglesToBasis( QAngle{ 0.0f, h.angles.y, 0.0f }, nf, nr, nu );
		const Vector top = Unit( Along( Vector{ 0, 0, 0 }, nf, m_magTop.x, nr, m_magTop.y, nu,
										m_magTop.z ) );
		// The shortest turn that takes it to straight up.
		Vector axis = { top.y, -top.x, 0.0f };
		const float l = sqrtf( axis.x * axis.x + axis.y * axis.y );
		axis = l > 0.001f ? Vector{ axis.x / l, axis.y / l, 0.0f } : nr;
		const float deg = acosf( top.z < -1.0f ? -1.0f : top.z > 1.0f ? 1.0f : top.z ) * 57.29578f;
		m_off.angles = BasisToAngles( RotateAboutAxis( nf, axis, deg ), RotateAboutAxis( nu, axis, deg ) );
	}

public:
	// The hand whose tilted axis (ComposeWeaponAngles) is `aim`.
	static QAngle Untilt( const QAngle& aim, float pitch, float yaw )
	{
		Vector f, r, u;
		AnglesToBasis( aim, f, r, u );
		if ( yaw != 0.0f )
			f = RotateAboutAxis( f, u, -yaw );
		if ( yaw != 0.0f )
			r = RotateAboutAxis( r, u, -yaw );
		if ( pitch != 0.0f )
		{
			f = RotateAboutAxis( f, r, pitch );
			u = RotateAboutAxis( u, r, pitch );
		}
		return BasisToAngles( f, u );
	}

private:
	IVRBackend* m_inner = nullptr;
	GamepadSettings m_settings;
	HANDLE m_thread = nullptr;

	// Shared with the worker, under m_lock.
	SRWLOCK m_lock = SRWLOCK_INIT;
	Raw m_raw;
	unsigned int m_tapped = 0;
	bool m_rumbling = false;
	WORD m_rumbleLow = 0, m_rumbleHigh = 0;
	DWORD m_rumbleUntil = 0;
	volatile bool m_noXInput = false;
	char m_dll[32] = {};

	Ds4Pad m_ds4;
	float m_gyroPitch = 0.0f, m_gyroYaw = 0.0f, m_gyroHeadYaw = 0.0f;
	DWORD m_gyroMs = 0, m_gyroHomeMs = 0;
	bool m_connected = false;
	bool m_active = false;
	bool m_armed = false;
	PadContext m_context = kPadGame;
	unsigned int m_down = 0;
	unsigned int m_swallow = 0;
	unsigned int m_switches = 0;
	bool m_crouch = false, m_zoom = false;
	int m_menuStick = 0;
	bool m_wantInspect = false, m_wantMag = false, m_reloadHeld = false, m_hasMag = false;
	DWORD m_selectMs = 0, m_selectTapMs = 0, m_lastMs = 0;
	float m_aim = 0.0f, m_inspect = 0.0f, m_mag = 0.0f;   // 0 .. 1, how far each has got
	bool m_sightValid = false;
	Vector m_sight = { 0, 0, 0 };
	float m_relief = 14.0f;
	Vector m_magTop = { 0, 0, 1 };
	float m_aimDistance = 400.0f;
	float m_trimPitch = 0.0f, m_trimYaw = 0.0f;
	VRInputState m_input;
	ControllerPose m_gun, m_off;
	bool m_puppet = false;
	ControllerPose m_puppetGun, m_puppetOff;
};

inline GamepadBackend& Pad()
{
	static GamepadBackend s_pad;
	return s_pad;
}

} // namespace sinvr
