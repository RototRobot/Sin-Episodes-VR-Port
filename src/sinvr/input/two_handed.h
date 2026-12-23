// Two-handed weapons: bring the off hand up to the foregrip and the gun points
// along the line between your hands.
//
// ---- THE BLEND IS ONE VECTOR ------------------------------------------------
//
// One-handed, the gun's direction comes from the weapon hand's own orientation
// through `ComposeWeaponAngles` -- controller pose plus the fixed
// controller-to-weapon tilt. Two-handed, that is the wrong source: a real rifle
// points wherever the two grips put it, and the rear hand's wrist angle stops
// mattering almost entirely.
//
// So when the grip is engaged the direction becomes
//
//     forward = normalize( offHand - weaponHand )
//
// in ROOM space, for the same reason everything else here is: both hands are
// already expressed in it, a snap turn moves neither relative to the other, and
// there is nothing to convert.
//
// ROLL is deliberately NOT taken from that vector -- a line between two points
// has no roll. It keeps coming from the weapon hand's wrist, so canting the gun
// still works while both hands are on it.
//
// ---- THE AIM AND THE MODEL MUST USE THE SAME ANGLES -------------------------
//
// This is the trap the handover already records at a cost of one session:
// applying the weapon tilt to the model but not to the aim put the shots 58
// degrees off the gun. The same applies here, more sharply, because the blend
// moves the direction by however far apart the player's hands are.
//
// So the blend is not applied here. It is handed to `VRCamera`, and BOTH the aim
// and the viewmodel ask `VRCamera::EffectiveWeaponAngles` for the angles in
// force. There is exactly one answer to "where is the gun pointing", and neither
// caller can accidentally get a different one.
//
// ---- WHERE THE FOREGRIP IS ---------------------------------------------------
//
// A point in the WEAPON HAND's own frame, per weapon, because a rifle's foregrip
// is most of an arm's length forward of the trigger while a pistol's support hand
// cups just below and ahead of the firing hand. Same shape as the per-weapon
// viewmodel offsets, keyed on the same model name from `IVModelInfo`, with the
// global values as the fallback for anything not tuned.
//
// The axes are the CONTROLLER's and do not agree with the player's -- a
// controller's forward runs along the handle, which reads as up-and-down through
// a headset. See hand_marker.h, where the same confusion is spelled out.
//
// ---- HYSTERESIS --------------------------------------------------------------
//
// Engage and release use different radii. With one threshold, a hand hovering at
// the boundary flickers the grip on and off several times a second, and since the
// grip changes where the gun POINTS that is far worse than a flickering
// indicator -- it would fight the player's aim.
#pragma once

#include <windows.h>
#include <math.h>
#include "../sdk/source_interfaces.h"
#include "../vr/vr_backend.h"
#include "zone_box.h"
#include "../../common/log.h"

namespace sinvr {

struct GripOffsets
{
	char key[32] = { 0 };
	float forward = 0.0f;
	float right = 0.0f;
	float up = 0.0f;
	// How much authority the hand-to-hand line has. See TwoHandedSettings.
	float blend = 1.0f;
	bool configured = false;   // false = use the global values
	bool fromCfg = false;      // set by the player's cfg: beats the pose tool
	// Measured from the pose tool's support hand on this gun (body_model.h
	// SupportPalmWorld), in the same weapon-hand frame. Used ahead of the
	// built-in numbers when present.
	bool poseValid = false;
	float poseForward = 0.0f, poseRight = 0.0f, poseUp = 0.0f;
	bool fromPose = false;     // Grip() result only: these numbers are the pose's
};

// ---- HOW THE OFF HAND TAKES HOLD -------------------------------------------
//
// Three ways, because they suit different people and different weapons and
// there is no single right answer.
//
//   kAuto    proximity alone. Bring the off hand to the foregrip and it takes
//            hold; move it away and it lets go. Nothing to press, works on
//            every controller including Vive wands. The original behaviour and
//            still the default.
//
//   kToggle  press the OFF HAND's grip inside the zone to take hold, press
//            again to let go. Best for long stretches of two-handed shooting,
//            because nothing has to be held down.
//
//   kHold    the off hand's grip must stay pressed. Closest to actually
//            gripping a rifle, and it cannot be left latched by accident.
//
// In BOTH button modes the radius only gates the grab. Once hold is taken, the
// button is the only thing that releases it -- moving the hand away does not.
// That is the point of choosing a button mode: the player decides when the gun
// is held, not the geometry.
//
// The button is the OFF hand's grip -- the right hand in left-handed mode, the
// left hand in right-handed mode -- and it is free because the three stick
// profiles bind NextWeapon on both grips while only the weapon hand's read is
// used. See VRInputState::offHandGrip.
//
// **Vive wands cannot use kToggle or kHold.** Their grips carry Use and Reload
// and NextWeapon sits on the application menu button, so there is no free grip
// to press. kAuto is the mode for wands, and it is why kAuto stays the default.
enum TwoHandedMode
{
	kTwoHandedAuto = 0,
	kTwoHandedToggle,
	kTwoHandedHold,
};

inline const char* TwoHandedModeName( int m )
{
	switch ( m )
	{
		case kTwoHandedToggle: return "toggle";
		case kTwoHandedHold:   return "hold";
		default:               return "auto";
	}
}

struct TwoHandedSettings
{
	// Off by default: it changes where the gun points, which is the most
	// disruptive thing this mod can do without warning.
	bool enabled = false;

	// Log every engage and release with the distance that caused it.
	bool debug = false;

	// auto / toggle / hold. See TwoHandedMode.
	int mode = kTwoHandedAuto;

	// How close the off hand must come to the foregrip point to engage, and how
	// far it must go to let go again. Release MUST be the larger.
	//
	// `radius` applies in EVERY mode -- it is what stops a grip pressed with the
	// hand by your side swinging the weapon round to point at your hip.
	//
	// `releaseRadius` applies ONLY to kAuto. In kToggle and kHold the button is
	// the only thing that lets go, so there is nothing for a release radius to
	// do; see the mode switch in Update.
	float radius = 6.0f;
	float releaseRadius = 9.0f;

	// The foregrip, in the weapon hand's own frame. Global fallback; per-weapon
	// values override it.
	float gripForward = 0.0f;
	float gripRight = 0.0f;
	float gripUp = 7.5f;

	// How much the hand-to-hand line steers the gun, 0..1.
	//
	// 1 is a rifle: the off hand sits well forward on the weapon, so the line
	// between the hands IS the barrel and the rear wrist stops mattering.
	//
	// 0 is a pistol, and it is not a cop-out. A pistol's support hand wraps
	// BESIDE and BELOW the firing hand rather than in front of it, so the
	// hand-to-hand vector points down and sideways and has nothing to do with
	// where the barrel is aimed -- letting it steer sends the gun somewhere the
	// player never pointed. The support hand is still detected, it just gets no
	// vote on direction.
	//
	// Anything between is a weighted average of the two forward vectors, which
	// is the right shape for a weapon gripped somewhere in between.
	float blend = 1.0f;

	// Take the foregrip from the pose tool's support hand (`support` in
	// sinvr_grips.ini) instead of the built-in numbers, measuring off hand
	// PALM to support PALM. A per-weapon cfg foregrip still wins.
	bool fromPose = true;          // two_handed_grip_from_pose

	// ---- THREE-POINT AIMING: the stock on the shoulder ----------------------
	//
	// Requested 2026-12-21. Two hands steady a gun; a stock in the shoulder
	// steadies it a great deal more, because the shoulder barely moves. So for
	// the scattergun and the assault rifle, while held two-handed, bringing the
	// gun hand back to the shoulder hands the aim to the line from the SHOULDER
	// to the front hand. The shoulder is estimated from the body (body_yaw.h),
	// on the gun hand's side; it eases in as the gun hand comes within
	// `stockReach` of it, so there is no jump when the gun is shouldered.
	bool shoulderStock = false;    // three_point_aim (off by default)
	float stockDown = 8.0f;        // three_point_shoulder_down: below the eyes
	float stockOut = 2.6f;         // three_point_shoulder_out: to the gun side
	float stockReach = 11.0f;     // three_point_reach: gun hand to shoulder, full effect
};

class TwoHanded
{
public:
	void SetSettings( const TwoHandedSettings& s )
	{
		m_settings = s;
		if ( m_settings.releaseRadius <= m_settings.radius )
			m_settings.releaseRadius = m_settings.radius + 2.0f;
	}
	const TwoHandedSettings& Settings() const { return m_settings; }

	// Per-weapon foregrip, from config at startup. Same keying as the viewmodel
	// offsets so one weapon means one name everywhere.
	void SetModelGrip( const char* key, float fwd, float right, float up,
					  float blend, bool fromCfg = false )
	{
		const int i = FindOrAdd( key );
		if ( i < 0 )
			return;
		m_models[i].forward = fwd;
		m_models[i].right = right;
		m_models[i].up = up;
		m_models[i].blend = blend;
		m_models[i].configured = true;
		m_models[i].fromCfg = fromCfg;
	}

	// The support palm as the pose tool puts it on the gun, measured in the
	// weapon hand's frame by the gun draw while one-handed. Smoothed, because
	// the gun as drawn trails the controller by a frame when it moves fast;
	// the true offset is a constant.
	void SetPoseGrip( const char* key, float fwd, float right, float up )
	{
		const int i = FindOrAdd( key );
		if ( i < 0 )
			return;
		GripOffsets& m = m_models[i];
		if ( !m.poseValid )
		{
			m.poseForward = fwd;
			m.poseRight = right;
			m.poseUp = up;
			m.poseValid = true;
			Log( "grip: %s foregrip from the pose tool's support hand -- fwd=%.1f right=%.1f "
				 "up=%.1f in the gun hand's frame%s (the built-in point was fwd=%.1f right=%.1f "
				 "up=%.1f)",
				 key, fwd, right, up,
				 m.fromCfg ? " -- NOT USED, the cfg sets this gun's foregrip"
				 : m_settings.fromPose ? "" : " -- not used, two_handed_grip_from_pose = 0",
				 m.forward, m.right, m.up );
			return;
		}
		const float k = 0.1f;
		m.poseForward += ( fwd - m.poseForward ) * k;
		m.poseRight += ( right - m.poseRight ) * k;
		m.poseUp += ( up - m.poseUp ) * k;
	}

	// Blade's off palm in the off controller's frame (forward, right, up), as
	// the body places the hand. With a pose foregrip the grab compares palm to
	// palm, so where the hand model sits on the controller cannot skew it.
	void SetOffPalm( float fwd, float right, float up )
	{
		m_offPalm = Vector{ fwd, right, up };
		m_offPalmValid = true;
	}

	// The off grip press this frame took or released the foregrip. Nothing
	// else may use the same press -- releasing the rifle's foregrip next to its
	// magazine used to pull the magazine out too.
	bool PressConsumed() const { return m_pressConsumed; }

	// Whether the player is actually holding a weapon. Pushed in rather than
	// derived from the model key: the key needs IVModelInfo to have resolved a
	// NAME, and "we could not identify the gun" must not read as "there is no
	// gun". See ViewModelAnim::WeaponInHand().
	void SetWeaponInHand( bool held ) { m_weaponInHand = held; }
	bool WeaponInHand() const { return m_weaponInHand; }

	void SetCurrentModel( const char* key )
	{
		if ( !key )
		{
			m_current = -1;
			return;
		}
		if ( m_current >= 0 && _stricmp( m_models[m_current].key, key ) == 0 )
			return;
		m_current = FindOrAdd( key );
		// The guns with a stock: the scattergun and the assault rifle.
		m_stockWeapon = strstr( key, "scattergun" ) != nullptr ||
						strstr( key, "assault_rifle" ) != nullptr;
		if ( m_current >= 0 && m_settings.enabled )
		{
			const GripOffsets g = Grip();
			Log( "grip: now holding %s -- foregrip at fwd=%.1f right=%.1f up=%.1f, "
				 "blend %.2f%s",
				 key, g.forward, g.right, g.up, g.blend,
				 m_models[m_current].configured
					 ? "" : " (global default -- not tuned for this weapon)" );
		}
	}

	// Once per frame, after the poses are fresh and BEFORE VRCamera::Apply, so
	// the angles it hands over are this frame's.
	void Update( IVRBackend& vr )
	{
		m_engaged = false;
		m_haveGrip = false;
		m_pressConsumed = false;

		if ( !m_settings.enabled && !m_settings.debug )
			return;

		const VRInputState& in = vr.Input();
		const bool gripHeld = in.valid && in.offHandGrip;
		const bool gripPressed = in.valid && in.offHandGripPressed;

		const ControllerPose& weapon = vr.WeaponHand();
		const ControllerPose& off = vr.OffHand();
		if ( !weapon.valid || !off.valid )
		{
			// A grip cannot be held by a hand that is not tracked. Released
			// rather than latched, or the gun would stay pointing along a line
			// to a controller that has gone to sleep.
			if ( m_wasEngaged && m_settings.debug )
				Log( "grip: released -- a hand stopped tracking" );
			m_wasEngaged = false;
			// A latch cannot survive a hand that is gone. Otherwise the gun is
			// still "held" by a controller on the desk, and comes back holding
			// it the moment tracking returns.
			m_latched = false;
			return;
		}

		// ---- NOTHING TO HOLD WITH TWO HANDS --------------------------------
		//
		// There is no gun, so there is no barrel for the hands to line up, and
		// the blend has nothing to mean. Engaging anyway pointed the ENGINE's
		// aim -- and therefore the player's movement basis -- straight down the
		// bare line between two empty hands. Measured on the intro maps: the
		// grip toggled on, latched, and put the aim 90 to 125 degrees away from
		// the head for the rest of the session.
		//
		// Same shape as the tracking case above: released, and the latch
		// dropped, so putting a weapon away cannot leave a grip held on it.
		if ( !m_weaponInHand )
		{
			if ( m_wasEngaged && m_settings.debug )
				Log( "grip: released -- no weapon in hand" );
			m_wasEngaged = false;
			m_latched = false;
			return;
		}

		// ---- the foregrip point, in the weapon hand's frame -----------------
		Vector fwdAxis, rightAxis, upAxis;
		Basis( weapon.angles, fwdAxis, rightAxis, upAxis );

		const GripOffsets g = Grip();
		m_gripRoom.x = weapon.position.x + fwdAxis.x * g.forward
					   + rightAxis.x * g.right + upAxis.x * g.up;
		m_gripRoom.y = weapon.position.y + fwdAxis.y * g.forward
					   + rightAxis.y * g.right + upAxis.y * g.up;
		m_gripRoom.z = weapon.position.z + fwdAxis.z * g.forward
					   + rightAxis.z * g.right + upAxis.z * g.up;
		m_haveGrip = true;

		// Palm to palm when the foregrip is the pose tool's support palm; the
		// controller itself against the hand-tuned points, as they were measured.
		Vector offAt = off.position;
		m_palmMeasured = g.fromPose && m_offPalmValid;
		if ( m_palmMeasured )
		{
			Vector of, orr, ou;
			Basis( off.angles, of, orr, ou );
			offAt.x += of.x * m_offPalm.x + orr.x * m_offPalm.y + ou.x * m_offPalm.z;
			offAt.y += of.y * m_offPalm.x + orr.y * m_offPalm.y + ou.y * m_offPalm.z;
			offAt.z += of.z * m_offPalm.x + orr.z * m_offPalm.y + ou.z * m_offPalm.z;
		}
		const float dx = offAt.x - m_gripRoom.x;
		const float dy = offAt.y - m_gripRoom.y;
		const float dz = offAt.z - m_gripRoom.z;
		m_distance = sqrtf( dx * dx + dy * dy + dz * dz );
		// Where the off hand is in the gun hand's frame, for the press report.
		{
			const float rx = offAt.x - weapon.position.x, ry = offAt.y - weapon.position.y,
						rz = offAt.z - weapon.position.z;
			m_offLocal = Vector{ rx * fwdAxis.x + ry * fwdAxis.y + rz * fwdAxis.z,
								 rx * rightAxis.x + ry * rightAxis.y + rz * rightAxis.z,
								 rx * upAxis.x + ry * upAxis.y + rz * upAxis.z };
		}
		const bool latchedBefore = m_latched;

		// Hysteresis: harder to reach than to keep. Without it the boundary
		// flickers the grip on and off several times a second, and since the
		// grip changes where the gun POINTS that is far worse than a flickering
		// indicator would be.
		const float gate = m_wasEngaged ? m_settings.releaseRadius : m_settings.radius;
		const bool inReach = ( m_distance <= gate );

		// ---- WHO DECIDES, AND WHO ONLY GATES -------------------------------
		//
		// Distance does two different jobs depending on the mode, and
		// conflating them was wrong:
		//
		//   kAuto             distance decides BOTH -- it engages and it
		//                     releases. Nothing else to consult.
		//   kToggle, kHold    distance only GATES THE GRAB. Once the button has
		//                     taken hold, the button is the only thing that
		//                     lets go.
		//
		// The button modes exist precisely so the player is in charge of when
		// the gun is held. Letting the radius release as well would mean a
		// deliberate grip could be broken by the hand drifting -- which is the
		// behaviour the player chose a button mode to escape. So there is no
		// release radius in these two: press again, or let go.
		//
		// The consequence is deliberate and worth stating: hold the grip and
		// move the off hand away, and the gun keeps pointing along the line to
		// it. That is what "still holding it" means, and the way out is the
		// same button that took hold.
		//
		// Grabbing uses the TIGHT radius, not the hysteresis gate. Hysteresis
		// only exists to stop a boundary flickering, and a boundary that is
		// crossed once on a button press cannot flicker.
		bool nowEngaged = false;
		switch ( m_settings.mode )
		{
			case kTwoHandedHold:
				if ( m_latched )
					m_latched = gripHeld;                 // the button, and only it
				else
				{
					m_latched = gripHeld && ( m_distance <= m_settings.radius );
					if ( gripPressed && !m_latched )
						NearMiss( g );
				}
				nowEngaged = m_latched;
				break;

			case kTwoHandedToggle:
				if ( gripPressed )
				{
					if ( m_latched )
						m_latched = false;                // the button, and only it
					else if ( m_distance <= m_settings.radius )
						m_latched = true;
					else
						NearMiss( g );
				}
				nowEngaged = m_latched;
				break;

			default:
				// Proximity alone, with hysteresis. No latch to keep.
				m_latched = false;
				nowEngaged = inReach;
				break;
		}
		if ( gripPressed && m_latched != latchedBefore )
		{
			m_pressConsumed = true;
			if ( m_latched )
			{
				++m_pressGrabs;
				m_lastGrab = m_offLocal;
				m_lastGrabDist = m_distance;
			}
		}

		// ---- the blend ------------------------------------------------------
		//
		// Straight from hand to hand. Note this uses the HAND positions, not the
		// foregrip point: the grip point decides WHETHER the player is holding
		// the gun two-handed, the hands decide where it then points. Using the
		// grip point here would make the gun swing about its own offset.
		const float bx = off.position.x - weapon.position.x;
		const float by = off.position.y - weapon.position.y;
		const float bz = off.position.z - weapon.position.z;
		const float len = sqrtf( bx * bx + by * by + bz * bz );

		// Three-point: with the gun hand at the shoulder, aim from the shoulder.
		float ax = bx, ay = by, az = bz, alen = len;
		m_stockWeight = 0.0f;
		if ( nowEngaged && m_settings.shoulderStock && m_stockWeapon )
		{
			Vector eye = vr.Hmd().position;
			float yaw = vr.Hmd().angles.y;
			const BodyFrameState& bf = BodyFrameNow();
			if ( bf.valid )
			{
				eye = bf.origin;
				yaw = bf.yaw;
			}
			const float yr = yaw * 0.01745329252f;
			// Source's right at this yaw; the gun hand's side.
			const float side = vr.IsLeftHanded() ? -1.0f : 1.0f;
			const Vector sh = { eye.x + sinf( yr ) * m_settings.stockOut * side,
								eye.y - cosf( yr ) * m_settings.stockOut * side,
								eye.z - m_settings.stockDown };
			m_shoulderRoom = sh;
			const float hx = weapon.position.x - sh.x, hy = weapon.position.y - sh.y,
						hz = weapon.position.z - sh.z;
			const float hd = sqrtf( hx * hx + hy * hy + hz * hz );
			m_stockDistance = hd;
			// Full at stockReach, fading out over the next 6 units.
			float w = ( m_settings.stockReach + 6.0f - hd ) / 6.0f;
			w = w < 0.0f ? 0.0f : ( w > 1.0f ? 1.0f : w );
			w = w * w * ( 3.0f - 2.0f * w );
			const float sx = off.position.x - sh.x, sy = off.position.y - sh.y,
						sz = off.position.z - sh.z;
			const float sl = sqrtf( sx * sx + sy * sy + sz * sz );
			if ( w > 0.0f && sl > 4.0f && len > 1.0f )
			{
				ax = bx / len * ( 1.0f - w ) + sx / sl * w;
				ay = by / len * ( 1.0f - w ) + sy / sl * w;
				az = bz / len * ( 1.0f - w ) + sz / sl * w;
				alen = sqrtf( ax * ax + ay * ay + az * az );
				m_stockWeight = w;
				if ( w > 0.99f && !m_wasStocked )
					++m_stockUses;
			}
			m_wasStocked = w > 0.99f;
		}

		if ( nowEngaged && len > 1.0f && alen > 1e-4f )
		{
			// Source's convention: pitch is positive DOWNWARDS.
			m_blend.x = -asinf( az / alen ) * 57.2957795130823f;
			m_blend.y = atan2f( ay, ax ) * 57.2957795130823f;
			m_blend.z = 0.0f;   // roll comes from the wrist, not from a line
			m_engaged = true;
		}

		if ( m_engaged != m_wasEngaged )
		{
			if ( m_engaged )
				++m_engagements;
			if ( m_settings.debug )
			{
				// Mode-honest: quoting a release radius in a button mode would
				// send anyone tuning this to a number that does nothing.
				char gates[64];
				if ( m_settings.mode == kTwoHandedAuto )
					_snprintf_s( gates, sizeof( gates ), _TRUNCATE,
								 "engage %.1f, release %.1f",
								 m_settings.radius, m_settings.releaseRadius );
				else
					_snprintf_s( gates, sizeof( gates ), _TRUNCATE,
								 "grab within %.1f, released by the button only",
								 m_settings.radius );

				Log( "grip: %s [%s] -- off hand %.1fu from the foregrip (%s), "
					 "hands %.1fu apart%s",
					 m_engaged ? "ENGAGED" : "released",
					 TwoHandedModeName( m_settings.mode ),
					 m_distance, gates, len,
					 m_settings.enabled ? "" : "  [measuring only]" );
			}
			m_wasEngaged = m_engaged;
		}
	}

	// True only when the blend should actually be applied. Debug mode measures
	// and reports without ever moving the gun.
	bool Active() const { return m_engaged && m_settings.enabled; }
	const QAngle& BlendedAngles() const { return m_blend; }

	// 0 leaves the gun entirely on the weapon hand; 1 hands it to the line
	// between the hands. Per weapon.
	float BlendWeight() const { return Grip().blend; }

	// Room-space foregrip point, for the marker that makes this tunable.
	bool GripPoint( Vector& out ) const
	{
		if ( !m_haveGrip )
			return false;
		out = m_gripRoom;
		return true;
	}
	bool Engaged() const { return m_engaged; }
	float Distance() const { return m_distance; }

	void LogState() const
	{
		if ( !m_settings.enabled && !m_settings.debug )
			return;

		const GripOffsets g = Grip();
		Log( "grip: two-handed %s | %s | off hand %.1fu from the foregrip "
			 "(engage %.1f release %.1f) | grip fwd=%.1f right=%.1f up=%.1f blend %.2f%s "
			 "| engaged %u times",
			 m_settings.enabled ? "ON" : "OFF (measuring only)",
			 m_weaponInHand
				 ? ( m_engaged ? "HOLDING" : "one-handed" )
				 : "UNARMED -- grip cannot engage",
			 m_distance, m_settings.radius, m_settings.releaseRadius,
			 g.forward, g.right, g.up, g.blend,
			 g.fromPose ? " (pose tool, palm to palm)"
			 : g.fromCfg ? " (cfg)"
			 : g.configured ? " (built-in)" : " (global)",
			 m_engagements );
		if ( m_pressGrabs || m_nearMisses )
			Log( "grip: %u grab(s), %u near miss(es) | last grab %.1fu from the foregrip with the "
				 "hand at fwd=%.1f right=%.1f up=%.1f", m_pressGrabs, m_nearMisses,
				 m_lastGrabDist, m_lastGrab.x, m_lastGrab.y, m_lastGrab.z );
		if ( m_settings.shoulderStock )
			Log( "grip: three-point aiming ON for the scattergun and rifle | %s | gun hand "
				 "%.1fu from the shoulder (full at %.1f) | shouldered %u time(s)",
				 m_stockWeapon ? ( m_stockWeight > 0.0f ? "ON THE SHOULDER" : "off the shoulder" )
							   : "not a stocked gun",
				 m_stockDistance, m_settings.stockReach, m_stockUses );
	}
	float StockWeight() const { return m_stockWeight; }

private:
	// Source's AngleVectors, sign conventions and all: pitch positive downwards,
	// right along -Y at zero yaw.
	static void Basis( const QAngle& a, Vector& fwd, Vector& right, Vector& up )
	{
		const float p = a.x * 0.01745329252f;
		const float y = a.y * 0.01745329252f;
		const float r = a.z * 0.01745329252f;
		const float sp = sinf( p ), cp = cosf( p );
		const float sy = sinf( y ), cy = cosf( y );
		const float sr = sinf( r ), cr = cosf( r );

		fwd = Vector{ cp * cy, cp * sy, -sp };
		right = Vector{ -sr * sp * cy + cr * sy,
						-sr * sp * sy - cr * cy,
						-sr * cp };
		up = Vector{ cr * sp * cy + sr * sy,
					 cr * sp * sy - sr * cy,
					 cr * cp };
	}

	// A press that came close but not close enough -- logged always, because
	// it is the measurement that says whether the grab point is in the right
	// place: where the hand actually was, in the gun hand's frame. Presses far
	// away are some other use of the off grip (pouch, belt, +use) and ignored.
	void NearMiss( const GripOffsets& g )
	{
		if ( m_distance > m_settings.radius * 2.5f )
			return;
		++m_nearMisses;
		Log( "grip: off grip pressed %.1fu from the foregrip (grabs within %.1f) -- %s at "
			 "fwd=%.1f right=%.1f up=%.1f, foregrip at fwd=%.1f right=%.1f up=%.1f (%s)",
			 m_distance, m_settings.radius, m_palmMeasured ? "palm" : "controller",
			 m_offLocal.x, m_offLocal.y, m_offLocal.z, g.forward, g.right, g.up,
			 g.fromPose ? "pose tool" : g.fromCfg ? "cfg" : g.configured ? "built-in" : "global" );
	}

	GripOffsets Grip() const
	{
		if ( m_current >= 0 && m_models[m_current].poseValid && m_settings.fromPose &&
			 !m_models[m_current].fromCfg )
		{
			GripOffsets out = m_models[m_current];
			out.forward = out.poseForward;
			out.right = out.poseRight;
			out.up = out.poseUp;
			out.fromPose = true;
			return out;
		}
		if ( m_current >= 0 && m_models[m_current].configured )
			return m_models[m_current];
		GripOffsets out;
		out.forward = m_settings.gripForward;
		out.right = m_settings.gripRight;
		out.up = m_settings.gripUp;
		out.blend = m_settings.blend;
		return out;
	}

	int FindOrAdd( const char* key )
	{
		if ( !key )
			return -1;
		for ( int i = 0; i < m_modelCount; ++i )
			if ( _stricmp( m_models[i].key, key ) == 0 )
				return i;
		if ( m_modelCount >= (int)( sizeof( m_models ) / sizeof( m_models[0] ) ) )
			return -1;
		const int i = m_modelCount++;
		strncpy_s( m_models[i].key, key, _TRUNCATE );
		return i;
	}

	TwoHandedSettings m_settings;

	GripOffsets m_models[8];
	int m_modelCount = 0;
	int m_current = -1;
	// Assumed true until told otherwise, so a build where the signal never
	// arrives behaves as it always did rather than losing the grip silently.
	bool m_weaponInHand = true;

	bool m_engaged = false;
	bool m_wasEngaged = false;
	bool m_haveGrip = false;
	// Button-driven intent, for kToggle and kHold. Unused by kAuto.
	bool m_latched = false;
	Vector m_gripRoom = { 0.0f, 0.0f, 0.0f };
	QAngle m_blend = { 0.0f, 0.0f, 0.0f };
	float m_distance = 0.0f;
	unsigned int m_engagements = 0;
	bool m_pressConsumed = false;
	bool m_palmMeasured = false;
	Vector m_offPalm = { 0.0f, 0.0f, 0.0f };
	bool m_offPalmValid = false;
	Vector m_offLocal = { 0.0f, 0.0f, 0.0f };
	unsigned int m_pressGrabs = 0;
	unsigned int m_nearMisses = 0;
	Vector m_lastGrab = { 0.0f, 0.0f, 0.0f };
	float m_lastGrabDist = 0.0f;
	bool m_stockWeapon = false;
	float m_stockWeight = 0.0f;
	float m_stockDistance = 0.0f;
	bool m_wasStocked = false;
	unsigned int m_stockUses = 0;
	Vector m_shoulderRoom = { 0.0f, 0.0f, 0.0f };
};

} // namespace sinvr
