// Which way the BODY faces, as opposed to the head.
//
// ---- WHY ---------------------------------------------------------------------------
//
// Reported 2026-12-20: every body zone -- the holsters, the magazine pouch, the
// melee and reload boxes -- swung round with the head, because they were all
// measured from the headset's position and yaw. Glance left at the shoulder
// holster and the holster moves left too, away from the hand reaching for it.
// The arm IK's shoulders did the same.
//
// With three tracked points there is no torso to measure, so it is estimated:
//
//   * a NECK, not the eyes, is the pivot. The eyes sit in front of and above
//     the neck, so a nod or a turn swings them through an arc; the neck barely
//     moves. It is the head's position less a fixed offset in the head's own
//     frame (body_neck_back, body_neck_down).
//   * the body YAW lags the head. Glances inside body_twist_max leave it where
//     it is; beyond that the head drags it along, as a neck that cannot twist
//     further would. Inside the limit it settles towards the head over
//     body_turn_seconds, so a real turn of the feet is followed and a glance is
//     not -- and where both hands are out in front it settles towards the
//     middle of them, which is a decent hint at where the chest points.
//
// What the zones then measure from is a "level eye": where the eyes would be
// if the head faced the body's way, level, on this neck. With the head facing
// forward that is exactly the eye, so every zone tuned before this still sits
// where it was.
//
// The result goes into BodyFrameNow() (zone_box.h), which ToBodyFrame reads, so
// every zone consumer uses it without being changed.
#pragma once

#include <math.h>
#include "zone_box.h"
#include "../vr/vr_backend.h"
#include "../../common/log.h"

namespace sinvr {

struct BodyYawSettings
{
	bool enabled = true;         // body_yaw_tracking
	float maxTwist = 40.0f;      // body_twist_max: degrees the head may turn from the body
	float followSeconds = 1.5f;  // body_turn_seconds: how quickly the body settles
	bool useHands = true;        // body_turn_hands
	float neckBack = 5.0f;       // body_neck_back: eyes in front of the neck, units
	float neckDown = 5.0f;       // body_neck_down: eyes above it
};

class BodyYawTracker
{
public:
	void SetSettings( const BodyYawSettings& s ) { m_settings = s; }
	const BodyYawSettings& Settings() const { return m_settings; }

	// On a recentre: the body faces where the head does, now.
	void Snap() { m_have = false; }

	void Update( IVRBackend& vr, float dt )
	{
		BodyFrameState& f = BodyFrameNow();
		const HmdPose& h = vr.Hmd();
		if ( !m_settings.enabled )
		{
			f.valid = false;
			m_have = false;
			return;
		}
		if ( !h.valid )
			return;   // keep the last frame rather than snapping to nothing

		// The head's axes (Source's AngleVectors).
		const float d = 0.01745329252f;
		const float sp = sinf( h.angles.x * d ), cp = cosf( h.angles.x * d );
		const float sy = sinf( h.angles.y * d ), cy = cosf( h.angles.y * d );
		const float sr = sinf( h.angles.z * d ), cr = cosf( h.angles.z * d );
		const float F[3] = { cp * cy, cp * sy, -sp };
		const float U[3] = { cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp };
		const Vector neck = { h.position.x - F[0] * m_settings.neckBack - U[0] * m_settings.neckDown,
							  h.position.y - F[1] * m_settings.neckBack - U[1] * m_settings.neckDown,
							  h.position.z - F[2] * m_settings.neckBack - U[2] * m_settings.neckDown };

		const float headYaw = h.angles.y;
		if ( !m_have )
		{
			m_yaw = headYaw;
			m_have = true;
		}

		// Where it settles: the head's way, or halfway to the hands when both
		// are out in front.
		float target = headYaw;
		m_handHint = false;
		if ( m_settings.useHands )
		{
			const ControllerPose& a = vr.RealWeaponHand();
			const ControllerPose& b = vr.RealOffHand();
			if ( a.valid && b.valid )
			{
				const float mx = 0.5f * ( a.position.x + b.position.x ) - neck.x;
				const float my = 0.5f * ( a.position.y + b.position.y ) - neck.y;
				if ( mx * mx + my * my > 8.0f * 8.0f )
				{
					const float handsYaw = atan2f( my, mx ) / d;
					const float dd = Wrap( handsYaw - headYaw );
					if ( fabsf( dd ) < 70.0f )
					{
						target = headYaw + 0.5f * dd;
						m_handHint = true;
					}
				}
			}
		}
		const float k = ( m_settings.followSeconds > 0.01f )
						  ? 1.0f - expf( -( dt > 0.0f ? dt : 0.0f ) / m_settings.followSeconds )
						  : 1.0f;
		m_yaw = Wrap( m_yaw + Wrap( target - m_yaw ) * k );

		// The neck only twists so far.
		const float twist = Wrap( headYaw - m_yaw );
		const float lim = m_settings.maxTwist > 0.0f ? m_settings.maxTwist : 0.0f;
		if ( twist > lim )
			m_yaw = Wrap( headYaw - lim );
		else if ( twist < -lim )
			m_yaw = Wrap( headYaw + lim );
		m_twist = Wrap( headYaw - m_yaw );
		if ( fabsf( m_twist ) > m_maxSeen )
			m_maxSeen = fabsf( m_twist );

		const float by = m_yaw * d;
		f.neck = neck;
		f.yaw = m_yaw;
		f.origin = { neck.x + cosf( by ) * m_settings.neckBack,
					 neck.y + sinf( by ) * m_settings.neckBack, neck.z + m_settings.neckDown };
		f.valid = true;
	}

	float Twist() const { return m_twist; }

	void LogState() const
	{
		if ( !m_settings.enabled )
		{
			Log( "body yaw: off (body_yaw_tracking = 0) -- zones turn with the head" );
			return;
		}
		Log( "body yaw: head %.0f deg from the body now, %.0f at most this session | twist "
			 "limit %.0f, settles over %.1f s%s | neck %.1f behind, %.1f below the eyes",
			 m_twist, m_maxSeen, m_settings.maxTwist, m_settings.followSeconds,
			 m_settings.useHands ? ( m_handHint ? ", hands leading" : ", hands (not out front)" )
								 : "", m_settings.neckBack, m_settings.neckDown );
	}

private:
	static float Wrap( float a )
	{
		while ( a > 180.0f )
			a -= 360.0f;
		while ( a < -180.0f )
			a += 360.0f;
		return a;
	}

	BodyYawSettings m_settings;
	bool m_have = false;
	float m_yaw = 0.0f;
	float m_twist = 0.0f;
	float m_maxSeen = 0.0f;
	bool m_handHint = false;
};

} // namespace sinvr
