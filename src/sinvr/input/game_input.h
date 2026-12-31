// Controller actions -> Source console commands.
//
// Source's movement and attack inputs are "+command"/"-command" pairs held by
// the engine's own key state, so the only thing this has to get right is
// EDGES: issue "+forward" once when the stick crosses the deadzone, "-forward"
// once when it comes back. Issuing "+forward" every frame is harmless but
// issuing "-forward" every frame means you never move.
//
// Going through ClientCmd rather than synthesising keyboard input is deliberate.
// Synthetic WM_KEYDOWN has to win a race with the game's own input polling and
// leaks into anything else focused; a console command lands in exactly one
// place, works while the engine has no window focus, and is what both reference
// mods do for this.
//
// Turning is NOT a console command. `bodyYaw` inside VRCamera is already the
// authority on where the player faces -- it is what the mouse feeds into -- so
// stick turn adds to it directly. Routing it through "+left"/"+right" would
// fight the camera for the same value and produce drift.
#pragma once

#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "../sdk/source_interfaces.h"
#include "../vr/vr_backend.h"
#include "../vr_camera.h"
#include "holster_zones.h"
#include "../../common/log.h"
#include "../../common/crash_handler.h"

namespace sinvr {

// Where "forward" is when the stick is pushed forward.
enum MovementDirection
{
	// The view. Source's own behaviour: +forward moves along the view yaw, which
	// is HMD-driven, so you walk where you look.
	kMoveDirHmd = 0,

	// The off-hand controller. Point the controller where you want to go and
	// look somewhere else -- the standard VR arrangement once hands are tracked,
	// and the reason it matters here is that it decouples walking from aiming.
	kMoveDirController = 1,
};

struct GameInputSettings
{
	bool enabled = true;

	MovementDirection movementDirection = kMoveDirHmd;

	// Below this the stick is treated as centred. Sticks rest slightly off zero,
	// and a generous deadzone stops drift walking you into walls while you stand
	// still. +forward and its kin are on or off; the speed is StickSpeed's.
	float moveDeadzone = 0.35f;
	// A light push walks, a full push runs (controller_walk). See StickSpeed.
	bool walk = true;
	float turnDeadzone = 0.35f;

	// Snap turning by default. Smooth stick turning is a well-known nausea
	// trigger for a lot of people and this is a fast shooter; smooth is
	// available for those who prefer it.
	// The arcade-reload gesture takes the reload command over when it is
	// enabled, so the button must stop driving it or the two fight for
	// the same +reload/-reload pair.
	bool suppressReloadButton = false;

	bool snapTurn = true;
	float snapDegrees = 30.0f;
	float smoothDegreesPerSecond = 120.0f;

	// ---- the TURN stick's vertical axis ----------------------------------
	//
	// It was read, logged and used for nothing. Turning only ever needed the
	// horizontal axis, so a whole analogue axis sat free on the one control
	// every headset has -- worth more than any remaining button, because it
	// exists on all four controllers including Vive wands, where every single
	// physical input was already spoken for.
	//
	// It follows handedness and the thumbstick swap for free: the backend picks
	// which physical stick feeds `Turn` before this ever sees it, so "down on
	// the stick you turn with" stays true in every configuration without this
	// code knowing which hand that is.
	bool turnStickCrouch = true;    // push DOWN to duck -- frees the grip
	bool turnStickGrenade = false;  // push UP to throw (only if zoom is off)
	bool turnStickZoom = false;     // push UP to zoom, held (the rifle has a real scope now)

	// The gun hand's grip held on its own (no trigger, not in a holster zone)
	// this long starts a grenade; letting go throws it. Squeezing the trigger
	// within the window makes it alt fire instead.
	float gripGrenadeDelay = 0.3f;

	// ---- THE OFF HAND'S GRIP, WHEN NOTHING ELSE WANTS IT ------------------
	//
	// On Touch and WMR every single input is spoken for -- both triggers, A/B,
	// X/Y, both sticks and both grips -- so grenades shipped with NO BUTTON AT
	// ALL and turn_stick_grenade was the only route to one.
	//
	// Except the off hand's grip is not really taken. The manifest binds
	// NextWeapon on BOTH grips, but the runtime reads it per device: the weapon
	// hand's grip draws from a holster, and the other one is left inert unless
	// two_handed_mode is `toggle` or `hold`. In the default `auto` mode nothing
	// uses it.
	//
	// So it carries grenades, and stands down the moment the foregrip wants it.
	// That is decided in dllmain from two_handed_mode rather than here -- this
	// file is told the answer, it does not go looking for it.
	bool offHandGrenade = true;
	bool manualGrenades = true;     // manual_grenades: grenades come from the belt

	// How far, and how straight. The second test is what stops a diagonal turn
	// from also crouching: the push has to be more vertical than horizontal, so
	// steering never triggers it however hard the stick is pushed sideways.
	float turnStickThreshold = 0.65f;

	// ---- the menu needs TWO presses ---------------------------------------
	//
	// A stick click is easy to catch by accident, and opening the menu
	// mid-firefight is worse than any other misfire in the game.
	//
	// Done HERE rather than in the binding, and that is the point. SteamVR
	// does support a `double` activation, but stacking a second button-mode
	// source onto a path a joystick source already claims did not fire -- and
	// from outside the runtime there is no way to see why. In the mod it is
	// four lines, it works identically on every controller, and it can be
	// logged. The project already uses exactly this shape for the numpad
	// reset, for exactly the same reason.
	bool menuDoubleClick = true;
	unsigned int menuDoubleClickMs = 400;

	// Log both edges of +use with the state that decides where it lands. Off by
	// default: it is an investigation aid, not telemetry. See the block in
	// Apply() for what it is chasing and why these particular fields.
	bool useTrace = false;

	// Resolve +use along the GAZE rather than along the gun.
	//
	// Measured 2026-09-01: with aim_source = controller the engine's aim pitch
	// is the controller's pose plus viewmodel_angle_pitch (58 degrees), so the
	// use trace runs 9-24 degrees BELOW where the player is looking. Confirmed
	// twice against the heartbeat: controller pitch -25 + 58 = 33 and the engine
	// had 33; -34 + 58 = 24 and the engine had 25. That is correct for shooting,
	// because the muzzle has to match the tilted gun model, and wrong for a use
	// trace, which the player aims with their eyes.
	//
	// Same mechanism melee already uses (melee_aim_forward), and it must be
	// OR'd into the SAME SetForceHeadAim call rather than written separately.
	bool useAimHead = true;

	// How long head aim outlives the button. The window is refreshed every frame
	// the button is down, so this is only the tail after release -- it exists
	// because ClientCmd is queued and the engine samples the button on a later
	// frame than the one we set it on.
	float useAimTailSeconds = 0.20f;

	// ---- USE AS A TAP -- the car that throws you straight back out ---------
	//
	// Caught by the vehicle watcher on 2026-10-07, first try: ONE +use at
	// 58.002, in the car at 58.014, out again at 58.047 -- with the button still
	// held throughout. Not a double press and not room-scale (no chase that
	// session). The car read the same held press as "get out".
	//
	// So a CLICK is sent as +use for ONE frame. That is all an impulse use
	// needs -- doors, buttons, pickups, getting in or out -- and the engine's
	// impulse bit guarantees the one frame is seen. A press still down at
	// useHoldMs is a HOLD instead, sent as one continuous press (chargers,
	// anything continuous). See Apply() for how the two are told apart.
	bool useTap = true;
	unsigned int useHoldMs = 250;
};

// Is this string safe to paste into a console command?
//
// Source's command buffer treats ';' and newline as separators and '"' as
// quoting, so any config value interpolated into a ClientCmd string must be
// restricted to characters that cannot end the command. Whitelist, not
// blacklist: the set of things a sound name legitimately contains is small and
// known, and the set of ways to escape a command interpreter is not.
//
// Length is capped well under the 96-byte command buffer so the name cannot be
// what truncates it.
inline bool IsSafeSoundName( const char* s )
{
	if ( !s || !*s )
		return false;

	size_t n = 0;
	for ( const char* p = s; *p; ++p, ++n )
	{
		if ( n >= 64 )
			return false;
		const unsigned char c = (unsigned char)*p;
		const bool ok = ( c >= 'A' && c <= 'Z' ) || ( c >= 'a' && c <= 'z' ) ||
						( c >= '0' && c <= '9' ) ||
						c == '.' || c == '_' || c == '-' || c == '/';
		if ( !ok )
			return false;
	}
	return true;
}

// Translates one frame of VRInputState into engine commands, remembering what it
// has already asserted so each +/- is issued exactly once.
class GameInput
{
public:
	void SetSettings( const GameInputSettings& s ) { m_settings = s; }
	const GameInputSettings& Settings() const { return m_settings; }
	// Reported so a menu that will not open can be told apart from a stick
	// click that never arrives: first presses climbing with opens at zero
	// means the button works and the second click is missing the window.
	unsigned int MenuFirstPresses() const { return m_menuFirstPresses; }
	unsigned int MenuOpens() const { return m_menuOpens; }

	// True while +use should resolve along the gaze rather than along the gun.
	// Read once per frame by the caller and OR'd with the melee window into the
	// SINGLE SetForceHeadAim call -- two writers would each track their own idea
	// of whether the flag is wanted and the last to clear it would win, which is
	// the same shape as the +duck two-writer bug this file already guards.
	bool UseAimHead() const
	{
		if ( !m_settings.useAimHead || m_useAimUntilMs == 0 )
			return false;
		return (DWORD)( GetTickCount() - m_useAimUntilMs ) > 0x80000000u;
	}

	// `dt` is real seconds since the last call, used only for smooth turning.
	// `moveYawOffset` is degrees to rotate the movement stick by before it is
	// resolved into +forward/+moveleft/... -- see RotateStick.
	void Apply( const EngineClient& engine, const VRInputState& inRaw,
				VRCamera& camera, float dt, float moveYawOffset )
	{
		if ( !m_settings.enabled || !engine.Valid() )
			return;
		// The off hand's grip is also the magazine and the foregrip: when either
		// has it, it is not a +use.
		VRInputState in = inRaw;
		if ( m_blockUse )
			in.use = false;

		if ( !in.valid )
		{
			// Controllers went away mid-press. Release everything rather than
			// leaving the engine holding +forward forever.
			ReleaseAll( engine );
			return;
		}

		// ---- movement ------------------------------------------------------
		float mx = in.moveX;
		float my = in.moveY;
		// Applied unconditionally: the caller works out the offset from BOTH the
		// movement source and the aim source, and it is exactly zero when they
		// agree. Gating it on movementDirection here would miss the case where
		// movement is head-relative but the engine is aiming with the
		// controller, which is the whole point of aim decoupling.
		if ( moveYawOffset != 0.0f )
			RotateStick( mx, my, moveYawOffset );
		m_lastMoveYawOffset = moveYawOffset;

		// Round when walking is on, or half a push on a diagonal would be inside
		// the deadzone on both axes and go nowhere; then the nearest of eight ways.
		float dz = m_settings.moveDeadzone;
		m_stickSpeed = 1.0f;
		if ( m_settings.walk )
		{
			const float push = sqrtf( mx * mx + my * my );
			if ( push > dz )
			{
				m_stickSpeed = StickSpeed( push, dz );
				dz = push * 0.3827f;    // sin 22.5
			}
		}

		Hold( engine, m_forward, my > dz, "+forward", "-forward" );
		Hold( engine, m_back, my < -dz, "+back", "-back" );
		Hold( engine, m_moveRight, mx > dz, "+moveright", "-moveright" );
		Hold( engine, m_moveLeft, mx < -dz, "+moveleft", "-moveleft" );

		// ---- held actions --------------------------------------------------
		// ---- the gun hand's grip: holster draw, alt fire, or a grenade -------
		{
			const DWORD now = GetTickCount();
			if ( in.weaponGripPressed )
			{
				m_gripDownMs = now;
				// A press inside a holster zone is a draw (handled below), and
				// nothing else for the rest of that squeeze.
				m_gripSpent = !m_handsFree && m_holsters && m_holsters->Settings().enabled &&
							  m_holsters->SlotForCurrentZone() > 0;
				m_gripTrigger = in.weaponTrigger;
			}
			if ( in.weaponGrip )
			{
				if ( in.weaponTrigger )
					m_gripTrigger = true;
				// With grenades on the belt (input/grenade_belt.h) a grenade is
				// taken from there instead, and the held grip does nothing.
				if ( ( !m_settings.manualGrenades || m_handsFree ) &&
					 !m_gripGrenade && !m_gripSpent && !m_gripTrigger && !m_blockAttack &&
					 (DWORD)( now - m_gripDownMs ) >=
						 (DWORD)( m_settings.gripGrenadeDelay * 1000.0f ) )
				{
					m_gripGrenade = true;
					++m_gripGrenades;
				}
			}
			else
			{
				m_gripGrenade = false;
				m_gripSpent = false;
				m_gripTrigger = false;
			}
		}
		const bool fire = in.weaponTrigger && !in.weaponGrip && !m_blockAttack;
		// Alt fire is the gun hand's grip + trigger only. The off hand's grip +
		// trigger used to do it too; that was redundant and is gone.
		const bool alt = in.pad ? in.attack2
								: !m_blockAttack && in.weaponTrigger && in.weaponGrip && !m_gripGrenade;
		Hold( engine, m_melee, in.pad ? in.melee : m_handsFree && in.offTrigger, "+melee", "-melee" );
		Hold( engine, m_attack, fire, "+attack", "-attack" );
		Hold( engine, m_attack2, alt, "+attack2", "-attack2" );
		Hold( engine, m_jump, in.jump, "+jump", "-jump" );
		// ---- USE, and the trace behind it ----------------------------------
		//
		// Chasing a soft lock on the intro car: the door opened, the player did
		// not end up in the car, and the driving script that waits on that never
		// fired. It worked on the retry, which is the signature of something
		// marginal rather than broken -- so what is wanted is the STATE at the
		// moment of the press, on the attempt that fails.
		//
		// Source resolves +use with a trace from the eye along the ENGINE's view
		// angles. With aim_source = controller those are the controller's, not
		// the head's, so two quantities decide where a use lands and neither is
		// visible to the player:
		//
		//   aimYaw   how far the engine's aim sat from the head. Taken from
		//            AimYawOffset() and NOT recomputed from the controller pose
		//            -- that is composed with weapon tilt, the two-handed blend,
		//            convergence and recoil, and measuring it the other way was
		//            already found to be up to 125 degrees out. Two routes to
		//            one quantity will not agree.
		//   posOff   how far the camera sat from the origin the trace starts
		//            from. Lean in to reach a door and you are still tracing
		//            from the player origin, which is not where you are looking
		//            from.
		//
		// Logged on BOTH edges, because in Source +use ENTERS *and* EXITS a
		// vehicle. How long it was held is evidence, not decoration: a press
		// that spans the entry could plausibly be read as an exit.
		//
		// frozen is here because FL_FROZEN is how this game hands control to a
		// script -- if the sequence started and then let go, that is a different
		// bug from the sequence never starting.
		// Head aim for the duration of the press plus a tail. Refreshed every
		// frame the button is down, so releasing simply lets it expire.
		//
		// NOTE the one-frame lag: this is read by the caller BEFORE Apply runs,
		// so the very first frame of a press still writes controller-aimed
		// angles. It does not matter and is not worth restructuring for -- the
		// shortest press measured on hardware was 156 ms (14 frames) and
		// ClientCmd is queued anyway, so the engine samples the button well
		// inside the window. The tail covers the other end.
		if ( m_settings.useAimHead && in.use )
			m_useAimUntilMs =
				GetTickCount() + (DWORD)( m_settings.useAimTailSeconds * 1000.0f );

		// Against the PHYSICAL button's last state, not m_use: with useTap the
		// command is released a frame after the press while the button is held.
		if ( m_settings.useTrace && in.use != m_usePhysWas )
		{
			const Vector& off = camera.PositionalOffset();
			const float   offLen = sqrtf( off.x * off.x + off.y * off.y + off.z * off.z );

			if ( in.use )
			{
				m_useDownMs = GetTickCount();
				const QAngle& va = camera.ViewAngles();
				const QAngle& ea = camera.LastWritten();
				// PITCH is printed as head-vs-engine because that is where the
				// error actually was, and the first version of this trace missed
				// it: it reported AimYawOffset() alone, which read under 5
				// degrees and made the aim look correct while the trace was
				// running up to 24 degrees low. There is no pitch equivalent in
				// VRCamera -- yaw is tracked because movement needs it -- so the
				// two angles are printed side by side and the delta with them.
				// WHERE the trace starts from, not just which way it points.
				//
				// This is the field the earlier versions of this trace lacked,
				// and it is the one that matters for an INTERMITTENT failure:
				// the same press from half a step further left is a different
				// trace. Source's FindUseEntity starts at the eye and takes the
				// best-aligned entity within PLAYER_USE_RADIUS, so with two use
				// targets close together -- a car door and a car seat -- which
				// one wins is decided by exactly this position and the angles
				// above. Log both, gather several presses that WORK and several
				// that do not, and diff them. A single failing press proves
				// nothing on a bug that only sometimes fires.
				const bool  haveOrg = camera.HaveEngineViewOrigin();
				const Vector& org = camera.EngineViewOrigin();

				Log( "use: PRESS | eye=(%.1f %.1f %.1f)%s | aim %s%s | pitch "
					 "head=%.1f engine=%.1f (delta %+.1f) | yaw head=%.1f "
					 "engine=%.1f (delta %+.1f) | posOffset=%.1f units%s%s | frozen=%d",
					 haveOrg ? org.x : 0.0f,
					 haveOrg ? org.y : 0.0f,
					 haveOrg ? org.z : 0.0f,
					 haveOrg ? "" : " (STALE -- no view setup this frame)",
					 camera.AimFromController() ? "from CONTROLLER" : "from head",
					 camera.ForceHeadAim() ? " (head-aim FORCED)" : "",
					 va.x, ea.x, ea.x - va.x,
					 va.y, ea.y, ea.y - va.y,
					 offLen,
					 camera.PositionalClamped() ? " CLAMPED" : "",
					 camera.PositionalCollided() ? " COLLIDED" : "",
					 camera.PlayerFrozen() ? 1 : 0 );
			}
			else
			{
				Log( "use: RELEASE after %lu ms | posOffset=%.1f units | frozen=%d",
					 (unsigned long)( GetTickCount() - m_useDownMs ),
					 offLen,
					 camera.PlayerFrozen() ? 1 : 0 );
			}
		}

		// ---- USE: a CLICK or a HOLD, decided before anything is sent ------
		// See GameInputSettings::useTap for the car that made this necessary.
		//
		// The first version sent a one-frame tap on every press and switched to
		// a hold at useHoldMs. Tested 2026-10-18 at a health station: it
		// stuttered -- the tap started the station, the gap stopped it, the
		// hold started it again. A press cannot be both, so it is now held back
		// until it is known which it is:
		//
		//   released before useHoldMs   a CLICK: one-frame tap, sent on release
		//   still down at useHoldMs     a HOLD: one continuous press from then
		//                               until release -- no tap in front of it
		//
		// A click costs its own length in latency (presses measure ~150 ms),
		// and the car still only ever sees a one-frame tap from a click. A hold
		// that puts the player into (or out of) a vehicle is released the moment
		// the vehicle watcher sees it happen, so a held Use cannot be read as
		// the press to get straight back out.
		{
			bool wantUse = in.use;
			if ( m_settings.useTap )
			{
				const DWORD now = GetTickCount();
				wantUse = false;
				if ( m_useTapAsked && !in.use && !m_usePhysWas && !m_useTapPending )
				{
					wantUse = true;
					m_useTapPending = true;
				}
				else if ( m_useTapPending )
				{
					// The frame after a click was sent: let it go. A new press
					// landing on this very frame still starts its own timer.
					m_useTapPending = false;
					if ( in.use && !m_usePhysWas )
					{
						m_usePressMs = now;
						m_useHolding = false;
						m_useVehicleChanged = false;
					}
				}
				else if ( in.use && !m_usePhysWas )
				{
					// Down: nothing yet. Wait to see which kind of press it is.
					m_usePressMs = now;
					m_useHolding = false;
					m_useVehicleChanged = false;
				}
				else if ( in.use )
				{
					if ( !m_useHolding && ( now - m_usePressMs ) >= m_settings.useHoldMs )
					{
						m_useHolding = true;
						m_useVehicleAtPress = m_inVehicle;
					}
					if ( m_useHolding )
					{
						if ( m_inVehicle != m_useVehicleAtPress )
							m_useVehicleChanged = true;   // this hold got us in or out
						wantUse = !m_useVehicleChanged;
					}
				}
				else if ( m_usePhysWas && !m_useHolding )
				{
					// Up before it became a hold: a click. One frame, now.
					wantUse = true;
					m_useTapPending = true;
				}
				else
				{
					m_useHolding = false;
				}
			}
			else if ( m_useTapAsked )
				wantUse = true;
			m_useTapAsked = false;
			m_usePhysWas = in.use;
			Hold( engine, m_use, wantUse, "+use", "-use" );
		}
		// Driven to false rather than skipped when the gesture owns it, so
		// a button held at the moment the setting changes is released
		// exactly once instead of sticking down forever.
		Hold( engine, m_reload,
			  ( !in.pad && ( ( m_settings.suppressReloadButton && !m_handsFree ) || m_blockReloadButton ) ) ? false : in.reload,
			  "+reload", "-reload" );
		// Down on the turn stick ducks. ORed with the button and the physical
		// crouch so there is still exactly ONE writer of +duck -- two would each
		// track their own idea of whether it is held and the last to release
		// would win, which is how a player gets stuck crouching.
		m_stickCrouch = m_settings.turnStickCrouch && StickPushed( in, -1.0f );
		m_stickZoom = m_settings.turnStickZoom && StickPushed( in, +1.0f );
		m_stickGrenade = !m_settings.turnStickZoom && m_settings.turnStickGrenade &&
						 StickPushed( in, +1.0f );
		Hold( engine, m_zoom, m_stickZoom && !in.pad, "+zoom", "-zoom" );

		// Never on a ladder: off the ground the game draws the feet up to the head, which
		// throws the player up it.
		Hold( engine, m_crouch, !m_onLadder && ( in.crouch || m_physicalCrouch || m_stickCrouch ),
			  "+duck", "-duck" );

		// SiN has a STANDALONE grenade throw -- `bind "g" "+grenade"` in its own
		// config_default.cfg, and the command is present in client.dll. This is
		// NOT the assault rifle's alt fire, which this project previously
		// concluded was the only grenade in the game. That conclusion came from
		// reading the weapon scripts and never checking the key binds.
		// HELD, not pressed: `+grenade` is a hold, and the off-hand grip gives
		// a hold for free. Using the press edge would throw on contact and
		// remove any control over the throw.
		// Not while a manual reload has the off hand (it grips to take a magazine).
		const bool gripGrenade = m_settings.offHandGrenade && in.offHandGrip && !m_blockAttack;
		Hold( engine, m_grenade,
			  in.grenade || m_stickGrenade || gripGrenade || m_gripGrenade || m_beltGrenade,
			  "+grenade", "-grenade" );

		// ---- one-shots -----------------------------------------------------
		// Grip on the weapon hand. Inside a holster zone it draws that zone's
		// weapon directly; everywhere else it keeps its original meaning and
		// cycles. Reusing the button this way means no manifest change and no
		// rebinding for anyone, and a player who never reaches for a zone sees
		// no difference at all.
		if ( in.nextWeapon && !m_beltAtHand )
		{
			const int slot = m_holsters && !m_handsFree ? m_holsters->SlotForCurrentZone() : 0;
			if ( m_holsters )
				m_holsters->NotePress( slot > 0 );
			if ( slot > 0 )
			{
				char cmd[16];
				_snprintf_s( cmd, sizeof( cmd ), _TRUNCATE, "slot%d\n", slot );
				engine.ClientCmd( cmd );

				// `slotN` under hud_fastswitch is SILENT -- it returns from
				// FastWeaponSwitch before the engine's own EmitSound, so a
				// holster draw had no audible confirmation while the cycle it
				// replaced did. Issued separately rather than by turning
				// fastswitch off, because fastswitch is what makes the draw
				// instant, which is the whole point of reaching for it.
				// See the note on HolsterSettings::drawSound.
				const char* snd = m_holsters->Settings().drawSound;
				// Validated, because this is the ONE place a config STRING
					// reaches the engine's command interpreter. Source splits a
					// command buffer on ';' and newline, so an unchecked value
					// here turns `holster_draw_sound` into arbitrary console
					// execution every time the player draws from a holster --
					// and this mod sets `sv_cheats 1`, so the reachable surface
					// is the whole cheat-flagged command set.
					//
					// The realistic vector is not someone editing their own
					// file, which needs no exploit: it is a tuned sinvr.cfg
					// passed between players, which is a normal thing for a mod
					// to have happen. A sound name is [A-Za-z0-9._/-] and
					// nothing else, so the whitelist costs nothing.
					if ( snd && *snd && IsSafeSoundName( snd ) )
				{
					char play[96];
					_snprintf_s( play, sizeof( play ), _TRUNCATE,
								 "playgamesound %s\n", snd );
					engine.ClientCmd( play );
				}
			}
			// Outside a zone the grip no longer cycles weapons: held, it is the
			// grenade, and the weapon menu (the off hand's upper button) replaced
			// cycling. holster_grip_cycles is retired with it.
		}
		if ( in.prevWeapon )
			engine.ClientCmd( "invprev\n" );
		if ( in.flashlight )
			engine.ClientCmd( "impulse 100\n" );
		// The turn stick's click: once for the flashlight, twice for the pause
		// menu. The flashlight waits out the double-click window so a double
		// click does not flick it on and off on the way to the menu.
		{
			const DWORD now = GetTickCount();
			if ( in.turnClickPressed && m_settings.menuDoubleClick )
				m_flashPendingMs = m_flashPendingMs ? 0 : ( now | 1 );
			if ( m_flashPendingMs &&
				 (DWORD)( now - m_flashPendingMs ) >= m_settings.menuDoubleClickMs )
			{
				m_flashPendingMs = 0;
				engine.ClientCmd( "impulse 100\n" );
			}
		}
		if ( in.pad ? in.menu : MenuPressed( in.menu ) )
			SendEscapeKey();
		// The off hand's grip, double-clicked: the police radio. Held from the
		// second press until that grip is let go -- which works whether SiN
		// treats +policeradio as a hold or as a toggle. Not while the grip is
		// busy with a magazine or the foregrip.
		{
			const DWORD now = GetTickCount();
			if ( in.offHandGripPressed && !m_blockUse )
			{
				if ( m_offGripClickMs &&
					 (DWORD)( now - m_offGripClickMs ) < m_settings.menuDoubleClickMs )
				{
					m_offGripClickMs = 0;
					m_radioHeld = true;
					++m_radioOpens;
					Log( "input: police radio (off-hand grip double click)" );
				}
				else
					m_offGripClickMs = now | 1;
			}
			if ( !in.offHandGrip || m_blockUse )
				m_radioHeld = false;
			if ( in.pad )
				m_radioHeld = in.radio;
			Hold( engine, m_radio, m_radioHeld, "+policeradio", "-policeradio" );
		}
		// The move stick's click recentres at once (harmless twice); a double
		// click is the VR settings menu.
		if ( in.pad )
		{
			if ( in.recenter )
				camera.Recenter();
			if ( in.vrMenu )
				++m_vrMenuRequests;
		}
		else if ( in.recenter )
		{
			camera.Recenter();
			const DWORD now = GetTickCount();
			if ( m_moveClickMs && (DWORD)( now - m_moveClickMs ) < m_settings.menuDoubleClickMs )
			{
				m_moveClickMs = 0;
				++m_vrMenuRequests;
				Log( "input: VR settings menu requested (double click)" );
			}
			else
				m_moveClickMs = now | 1;
		}

		// ---- turning -------------------------------------------------------
		Turn( in.turnX, camera, dt );
	}

	// The MENU button, and ONLY that, for when the rest of input is held off.
	//
	// Gating gameplay input on menus introduced a trap: the button could OPEN a
	// menu and then never close it, because Apply() -- which reads it -- stops
	// being called the moment a menu appears. Escape has to work from both sides
	// or it is not a menu button, it is a menu opener.
	// Opening the menu needs the KEY, not a command.
	//
	// `escape` really is a registered command -- its help string is in
	// engine.dll -- and the double-click detector really was firing: the log
	// read `6 first presses, 4 opened` while the menu stayed shut the whole
	// time. So the command was reaching the engine and being dropped.
	//
	// IVEngineClient::ClientCmd will not run an engine-level command; it is for
	// the client ones this file already uses successfully (invnext, impulse 100,
	// the +/- pairs). There is no console command that opens the menu in this
	// build either -- engine.dll has `gameui_hide` but no `gameui_activate`,
	// because the 2004 engine handles ESC inside its own key handler rather
	// than through a command.
	//
	// So the key is synthesised. The handover's warning about synthetic input is
	// about HELD movement racing the engine's per-frame poll; a one-shot toggle
	// has no held state to get wrong, and this is the same SendInput path the
	// menu pointer already uses for its clicks.
	static void SendEscapeKey()
	{
		INPUT in[2] = {};
		in[0].type = INPUT_KEYBOARD;
		in[0].ki.wVk = VK_ESCAPE;
		in[0].ki.wScan = (WORD)MapVirtualKey( VK_ESCAPE, MAPVK_VK_TO_VSC );
		in[1] = in[0];
		in[1].ki.dwFlags = KEYEVENTF_KEYUP;
		SendInput( 2, in, sizeof( in[0] ) );
	}

	// True only on the SECOND press inside the window.
	//
	// Shared by both entry points, so opening and closing a menu take the same
	// gesture -- Apply() runs in gameplay and ApplyMenuOnly() runs while a menu
	// is up, and a menu button that opens with two clicks but closes with one
	// would be its own kind of wrong.
	bool MenuPressed( bool pressed )
	{
		if ( !pressed )
			return false;
		if ( !m_settings.menuDoubleClick )
			return true;

		const DWORD now = GetTickCount();
		if ( m_lastMenuPressMs != 0 &&
			 ( now - m_lastMenuPressMs ) < m_settings.menuDoubleClickMs )
		{
			m_lastMenuPressMs = 0;      // consumed, so three clicks are not two menus
			++m_menuOpens;
			return true;
		}
		m_lastMenuPressMs = now;
		++m_menuFirstPresses;
		return false;
	}

	// Is the TURN stick pushed hard enough, and straight enough, in `sign`?
	//
	// The second test is the one that matters. Without it, steering hard while
	// the thumb drifts low would duck the player mid-turn -- and a stick is
	// pushed diagonally far more often than anyone expects. Requiring the push
	// to be more vertical than horizontal makes turning and this gesture
	// mutually exclusive by construction rather than by a tuned threshold.
	bool StickPushed( const VRInputState& in, float sign ) const
	{
		const float y = in.turnY * sign;
		if ( y < m_settings.turnStickThreshold )
			return false;
		const float ax = in.turnX < 0.0f ? -in.turnX : in.turnX;
		return y > ax;
	}

	void ApplyMenuOnly( const EngineClient& engine, const VRInputState& in )
	{
		if ( !engine.Valid() || !in.valid )
			return;
		if ( in.pad ? in.menu : MenuPressed( in.menu ) )
			SendEscapeKey();
	}

	// Public so the hook can call it when VR input stops owning the game --
	// leaving +attack asserted while the player takes the headset off is the
	// kind of bug that empties a magazine into a wall.
	void ReleaseAll( const EngineClient& engine )
	{
		if ( !engine.Valid() )
			return;
		m_stickSpeed = 1.0f;
		Hold( engine, m_forward, false, "+forward", "-forward" );
		Hold( engine, m_back, false, "+back", "-back" );
		Hold( engine, m_moveLeft, false, "+moveleft", "-moveleft" );
		Hold( engine, m_moveRight, false, "+moveright", "-moveright" );
		Hold( engine, m_attack, false, "+attack", "-attack" );
		Hold( engine, m_attack2, false, "+attack2", "-attack2" );
		Hold( engine, m_jump, false, "+jump", "-jump" );
		Hold( engine, m_use, false, "+use", "-use" );
		// Apply() is not called while released, so the physical edge tracking
		// would go stale -- and a press after the menu would read as a hold.
		m_usePhysWas = false;
		m_useTapPending = false;
		m_useHolding = false;
		Hold( engine, m_reload, false, "+reload", "-reload" );
		Hold( engine, m_crouch, false, "+duck", "-duck" );
		Hold( engine, m_grenade, false, "+grenade", "-grenade" );
		Hold( engine, m_zoom, false, "+zoom", "-zoom" );
		Hold( engine, m_radio, false, "+policeradio", "-policeradio" );
		Hold( engine, m_melee, false, "+melee", "-melee" );
		m_radioHeld = false;
		m_offGripClickMs = 0;
		m_gripGrenade = false;
		m_gripSpent = false;
		m_gripTrigger = false;
		m_flashPendingMs = 0;
	}

	// Move-stick double clicks so far: the VR settings menu opens on a change.
	unsigned int VrMenuRequests() const { return m_vrMenuRequests; }

	// Physical crouching, ORed into the crouch button below.
	//
	// Fed in rather than driving "+duck" itself, so there stays exactly ONE
	// writer on that command pair. Two writers would each track their own
	// idea of whether it is held, and the one that released last would win --
	// which is how a player ends up stuck crouching after letting go of a
	// button they were not the last to press.
	void SetPhysicalCrouch( bool v ) { m_physicalCrouch = v; }
	void SetOnLadder( bool v ) { m_onLadder = v; }
	// Manual reload (manual_reload.h), set each frame before Apply: the trigger
	// is held off from the magazine drop until the rack, and the reload button
	// is the reload's own.
	// The off hand's grip is busy (magazine, foregrip): not a +use this frame.
	void SetUseBlock( bool v ) { m_blockUse = v; }
	// One click of Use, from something that took the grip and did not need it.
	void ClickUse() { m_useTapAsked = true; }
	// The hands do nothing by themselves (an animated character): the buttons do.
	// Hold the gun hand's grip for a grenade, the off hand's trigger hits.
	void SetHandsFree( bool v ) { m_handsFree = v; }
	unsigned int GripGrenades() const { return m_gripGrenades; }
	// The grenade belt: the gun hand is on a grenade (its grip press is a grab,
	// not a holster draw), and +grenade is held while one is in the hand.
	void SetBeltGrenade( bool atHand, bool hold )
	{
		m_beltAtHand = atHand;
		m_beltGrenade = hold;
	}
	void SetReloadBlocks( bool attack, bool reloadButton )
	{
		m_blockAttack = attack;
		m_blockReloadButton = reloadButton;
	}

	// Optional. Null means the grip behaves exactly as it always did.
	void SetHolsterZones( HolsterZones* h ) { m_holsters = h; }

	// The share of full speed for a push of the stick: a steady walk for the first
	// part of the travel, then up to a run just short of the end. The walk is 95
	// of the game's 237.5 u/s: below 90 the game plays no footsteps.
	static float StickSpeed( float push, float deadzone )
	{
		constexpr float kWalk = 0.4f, kRunAt = 0.9f, kWalkPart = 0.5f;
		if ( push >= kRunAt || deadzone >= kRunAt - 0.05f )
			return 1.0f;
		const float t = ( push - deadzone ) / ( kRunAt - deadzone );
		return t <= kWalkPart ? kWalk : kWalk + ( 1.0f - kWalk ) * ( t - kWalkPart ) / ( 1.0f - kWalkPart );
	}
	// As of the last Apply; 1 when the stick is centred, so a keyboard runs.
	float StickSpeedNow() const { return m_stickSpeed; }

	// Diagnostics for the heartbeat.
	unsigned int CommandsIssued() const { return m_commandsIssued; }
	float LastTurnDelta() const { return m_lastTurnDelta; }
	float LastMoveYawOffset() const { return m_lastMoveYawOffset; }

private:
	float m_stickSpeed = 1.0f;

	// Controller-relative movement, done entirely on this side.
	//
	// Source's +forward moves along the VIEW yaw, and there is no cvar for
	// "move along something else". But the four movement commands are just the
	// view frame's axes, so rotating the stick vector by (controller yaw - view
	// yaw) before deciding which ones to press lands the player in the right
	// direction with no engine change at all.
	//
	// The offset simplifies pleasantly. Controller and head are both in room
	// space, and both map to world by the same (bodyYaw + recenterOffset):
	//
	//     controllerWorld - viewWorld
	//       = (ctrlRoom + body + offset) - (hmdRoom + body + offset)
	//       = ctrlRoom - hmdRoom
	//
	// so no world conversion is needed anywhere -- it is just the room-space yaw
	// between the two devices.
	//
	// Movement stays quantised to the engine's four directions, so this is a
	// nearest-of-four approximation, not free 360 strafing. With a 0.35 deadzone
	// that is what the stick gives you anyway.
	static void RotateStick( float& x, float& y, float degrees )
	{
		const float r = degrees * 0.01745329252f;
		const float c = cosf( r );
		const float s = sinf( r );
		const float nx = x * c - y * s;
		const float ny = x * s + y * c;
		x = nx;
		y = ny;
	}

	void Hold( const EngineClient& engine, bool& state, bool want,
			   const char* onCmd, const char* offCmd )
	{
		if ( state == want )
			return;
		state = want;
		engine.ClientCmd( want ? onCmd : offCmd );
		++m_commandsIssued;

		// Every button edge into the breadcrumbs -- the vehicle watcher reads
		// them back when a car throws the player out, and a double +use is the
		// first thing to look for. Not movement and not firing: those change
		// many times a second and would push everything else out of the ring.
		if ( strstr( onCmd, "forward" ) == nullptr && strstr( onCmd, "back" ) == nullptr &&
			 strstr( onCmd, "moveleft" ) == nullptr && strstr( onCmd, "moveright" ) == nullptr &&
			 strstr( onCmd, "attack" ) == nullptr )
			Breadcrumb( "input %s", want ? onCmd : offCmd );
	}

	void Turn( float x, VRCamera& camera, float dt )
	{
		m_lastTurnDelta = 0.0f;
		m_smoothTurnRate = 0.0f;
		const float dz = m_settings.turnDeadzone;

		if ( m_settings.snapTurn )
		{
			// One step per push. The stick has to return inside the deadzone
			// before it will fire again, otherwise holding it spins.
			if ( fabsf( x ) <= dz )
			{
				m_snapArmed = true;
				return;
			}
			if ( !m_snapArmed )
				return;
			m_snapArmed = false;
			m_lastTurnDelta = ( x > 0.0f ) ? m_settings.snapDegrees : -m_settings.snapDegrees;
		}
		else
		{
			if ( fabsf( x ) <= dz )
				return;
			// Rescale so the deadzone edge is zero speed rather than full speed.
			const float span = 1.0f - dz;
			const float mag = ( fabsf( x ) - dz ) / ( span > 0.0f ? span : 1.0f );
			const float dir = ( x > 0.0f ) ? 1.0f : -1.0f;
			m_lastTurnDelta = dir * mag * m_settings.smoothDegreesPerSecond * dt;
			m_smoothTurnRate = mag;
		}

		if ( m_lastTurnDelta != 0.0f )
			camera.AddBodyYaw( -m_lastTurnDelta );
	}

	GameInputSettings m_settings;

	bool m_forward = false;
	bool m_back = false;
	bool m_moveLeft = false;
	bool m_moveRight = false;
public:
	// For the recoil view lock: SiN's kick arrives as a change to the player's
	// networked view angles, so the only way to tell it from a real turn is to
	// know a shot is being fired.
	bool AttackHeld() const { return m_attack || m_attack2; }

	// For the comfort vignette: is the stick moving the player (any of the
	// four movement commands held), and how fast is it smoothly turning them,
	// 0..1 of full speed. Snap turns read 0 -- they are not smooth motion.
	bool StickMoving() const { return m_forward || m_back || m_moveLeft || m_moveRight; }
	float SmoothTurnRate() const { return m_smoothTurnRate; }

	// From the vehicle watcher, every frame. See useTap.
	void SetInVehicle( bool in ) { m_inVehicle = in; }

private:
	float m_smoothTurnRate = 0.0f;
	bool m_inVehicle = false;
	bool m_usePhysWas = false;
	bool m_useTapPending = false;
	bool m_useHolding = false;
	bool m_useVehicleAtPress = false;
	bool m_useVehicleChanged = false;
	DWORD m_usePressMs = 0;
	bool m_attack = false;
	bool m_attack2 = false;
	bool m_jump = false;
	bool m_use = false;
	// Tick at the last +use edge, for the held-duration line in the use trace.
	DWORD m_useDownMs = 0;
	// End of the gaze-aim window for +use. Wrap-safe, same test melee uses.
	DWORD m_useAimUntilMs = 0;
	bool m_reload = false;
	bool m_crouch = false;
	bool m_grenade = false;
	bool m_stickCrouch = false;
	DWORD m_lastMenuPressMs = 0;
	unsigned int m_menuFirstPresses = 0;
	unsigned int m_menuOpens = 0;
	bool m_stickGrenade = false;

	bool m_snapArmed = true;
	float m_lastTurnDelta = 0.0f;
	float m_lastMoveYawOffset = 0.0f;
	unsigned int m_commandsIssued = 0;
	HolsterZones* m_holsters = nullptr;
	bool m_physicalCrouch = false;
	bool m_onLadder = false;
	bool m_blockAttack = false;
	bool m_blockReloadButton = false;
	bool m_blockUse = false;
	bool m_useTapAsked = false;
	// The gun hand's grip (see Apply).
	DWORD m_gripDownMs = 0;
	bool m_gripSpent = false;
	bool m_handsFree = false;
	bool m_gripTrigger = false;
	bool m_gripGrenade = false;
	bool m_beltGrenade = false;
	bool m_beltAtHand = false;
	unsigned int m_gripGrenades = 0;
	bool m_zoom = false;
	bool m_melee = false;
public:
	bool Zooming() const { return m_zoom; }
private:
	bool m_stickZoom = false;
	DWORD m_flashPendingMs = 0;
	DWORD m_moveClickMs = 0;
	unsigned int m_vrMenuRequests = 0;
	// The police radio (off-hand grip double click).
	DWORD m_offGripClickMs = 0;
	bool m_radioHeld = false;
	bool m_radio = false;
	unsigned int m_radioOpens = 0;
};

} // namespace sinvr
