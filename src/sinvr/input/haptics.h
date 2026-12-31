// Controller vibration: the gun kicks in your hand, hits land, damage is felt.
//
// ---- WHERE THE EVENTS COME FROM -------------------------------------------------
//
// Not from the trigger. A trigger press is not a shot: the gun may be empty,
// mid-reload, between rounds of a burst, or in a menu, and full-auto fires many
// shots per press. Buzzing on the trigger would rumble an empty gun and miss
// every shot of a burst after the first.
//
// The viewmodel's ANIMATION is what the game itself uses to show a shot: every
// round fired starts a fire sequence (fire01..fire04, zoomfire...), and a repeat
// of the same sequence flips m_nNewSequenceParity, which ViewModelAnimation
// already watches. So one fire sequence starting = one shot, exactly as the
// game counted it, including the dry click of an empty gun ("dryfire") which
// gets its own tiny tick. The same stream also says when a melee swing HIT,
// when a grenade left the hand, when a weapon was drawn and when a reload began.
//
// Damage comes from the local player's m_iHealth, read by name: a drop between
// two frames is a hit, and its size sets the strength.
//
// ---- WHICH HAND ---------------------------------------------------------------
//
// Physical hands, worked out from handedness at the call: the weapon hand for
// the gun, the off hand for grenades, both for damage. A shot also reaches the
// off hand, more softly, while it holds the foregrip -- that is the hand that
// feels a rifle's recoil in real life.
#pragma once

#include <string.h>
#include "../vr/vr_backend.h"
#include "../render/viewmodel_anim.h"
#include "../../common/log.h"

namespace sinvr {

struct HapticsSettings
{
	bool enabled = true;       // haptics
	float strength = 1.0f;     // haptics_strength, scales every pulse, 0..1
	bool fire = true;          // haptics_fire: shots, the dry click, melee hits
	bool damage = true;        // haptics_damage: taking hits
	bool feedback = true;      // haptics_feedback: draw, reload, grenade, menu clicks
};

class ControllerHaptics
{
public:
	void SetSettings( const HapticsSettings& s )
	{
		m_settings = s;
		if ( m_settings.strength < 0.0f ) m_settings.strength = 0.0f;
		if ( m_settings.strength > 1.0f ) m_settings.strength = 1.0f;
	}
	const HapticsSettings& Settings() const { return m_settings; }

	// A viewmodel sequence just started. `modelKey` is the held gun
	// ("v_magnum"...), `twoHanded` whether the off hand is on the foregrip.
	void OnSequence( IVRBackend& vr, AnimCategory cat, const char* name,
					 const char* modelKey, bool twoHanded )
	{
		if ( !m_settings.enabled || !name )
			return;

		const int weapon = vr.IsLeftHanded() ? kHandLeft : kHandRight;
		const int off = ( weapon == kHandLeft ) ? kHandRight : kHandLeft;

		switch ( cat )
		{
			case kAnimFire:
			{
				if ( !m_settings.fire )
					return;
				if ( ContainsNoCase( name, "dryfire" ) )
				{
					Pulse( vr, weapon, 0.015f, 250.0f, 0.25f );
					++m_dry;
					return;
				}

				// Per gun: a hand-cannon kick, a quick rifle tap, a shotgun thump.
				float secs = 0.06f, hz = 120.0f, amp = 0.7f;
				if ( modelKey && strstr( modelKey, "v_magnum" ) )
				{
					secs = 0.08f; hz = 70.0f; amp = 1.0f;
				}
				else if ( modelKey && strstr( modelKey, "v_assault_rifle" ) )
				{
					secs = 0.045f; hz = 160.0f; amp = 0.55f;
				}
				else if ( modelKey && strstr( modelKey, "v_scattergun" ) )
				{
					secs = 0.13f; hz = 55.0f; amp = 1.0f;
				}
				// Alt fire is the heavier mode on all three guns.
				if ( ContainsNoCase( name, "altfire" ) )
				{
					secs *= 1.4f;
					amp = ( amp * 1.25f > 1.0f ) ? 1.0f : amp * 1.25f;
				}

				Pulse( vr, weapon, secs, hz, amp );
				if ( twoHanded )
					Pulse( vr, off, secs, hz, amp * 0.6f );
				++m_shots;
				return;
			}

			case kAnimMelee:
				// The swing itself is the player's own arm; only contact is news.
				if ( m_settings.fire && ContainsNoCase( name, "hit" ) )
				{
					Pulse( vr, weapon, 0.1f, 90.0f, 1.0f );
					++m_meleeHits;
				}
				return;

			case kAnimGrenade:
				if ( m_settings.feedback && ContainsNoCase( name, "toss" ) )
				{
					Pulse( vr, off, 0.06f, 120.0f, 0.6f );
					++m_ticks;
				}
				return;

			case kAnimDraw:
				// "draw", not "holster": the tick says the new gun is in the hand.
				if ( m_settings.feedback && ContainsNoCase( name, "draw" ) )
				{
					Pulse( vr, weapon, 0.03f, 200.0f, 0.35f );
					++m_ticks;
				}
				return;

			case kAnimReload:
				// The start of a reload only. "reload_end" closes one that already
				// ticked, and "pump" follows every scattergun shot, which already
				// buzzed as a shot.
				if ( m_settings.feedback && ContainsNoCase( name, "reload" ) &&
					 !ContainsNoCase( name, "end" ) )
				{
					Pulse( vr, weapon, 0.04f, 180.0f, 0.4f );
					++m_ticks;
				}
				return;

			default:
				return;
		}
	}

	// Once per gameplay frame with the local player's health, or -1 if it cannot
	// be read. Only a DROP is a hit; a rise is a pickup, a load or a respawn.
	void OnHealth( IVRBackend& vr, int health )
	{
		if ( health < 0 || health > 10000 )
		{
			m_lastHealth = -1;
			return;
		}
		const int prev = m_lastHealth;
		m_lastHealth = health;
		if ( prev < 0 || health >= prev || !m_settings.enabled || !m_settings.damage )
			return;

		const int dmg = prev - health;
		float k = (float)dmg / 40.0f;
		if ( k > 1.0f ) k = 1.0f;
		const float secs = 0.12f + 0.15f * k;
		const float amp = 0.4f + 0.6f * k;
		Pulse( vr, kHandLeft, secs, 60.0f, amp );
		Pulse( vr, kHandRight, secs, 60.0f, amp );
		++m_hits;
		m_lastDamage = dmg;
	}

	// Forget the last health reading: a level load or a menu must not make the
	// next reading look like a hit or a heal.
	void ResetHealth() { m_lastHealth = -1; }

	// A click the menu pointer actually sent, on the hand that is pointing.
	void OnMenuClick( IVRBackend& vr, bool offHandPoints )
	{
		if ( !m_settings.enabled || !m_settings.feedback )
			return;
		const int weapon = vr.IsLeftHanded() ? kHandLeft : kHandRight;
		const int hand = offHandPoints ? ( weapon == kHandLeft ? kHandRight : kHandLeft )
									   : weapon;
		Pulse( vr, hand, 0.02f, 220.0f, 0.3f );
		++m_ticks;
	}

	// The off hand's pick-up: 1 = held on to, 2 = in the hand.
	void OnGrab( IVRBackend& vr, int what )
	{
		if ( !m_settings.enabled || !m_settings.feedback || !what )
			return;
		const int off = vr.IsLeftHanded() ? kHandRight : kHandLeft;
		Pulse( vr, off, what == 2 ? 0.05f : 0.02f, what == 2 ? 110.0f : 220.0f, what == 2 ? 0.7f : 0.3f );
		++m_ticks;
	}

	void LogState( IVRBackend& vr ) const
	{
		if ( !m_settings.enabled )
		{
			Log( "haptics: off (haptics = 0)" );
			return;
		}
		Log( "haptics: %s, strength %.2f | fire %s, damage %s, feedback %s | %u shot(s), "
			 "%u dry click(s), %u melee hit(s), %u damage hit(s) (last %d), %u tick(s) "
			 "| %u pulse(s) sent, %u refused",
			 vr.HapticsBound() ? "bound" : "NOT BOUND -- no haptic action in actions\\",
			 m_settings.strength, m_settings.fire ? "on" : "off",
			 m_settings.damage ? "on" : "off", m_settings.feedback ? "on" : "off",
			 m_shots, m_dry, m_meleeHits, m_hits, m_lastDamage, m_ticks, m_sent, m_refused );
	}

private:
	void Pulse( IVRBackend& vr, int hand, float secs, float hz, float amp )
	{
		const float a = amp * m_settings.strength;
		if ( a <= 0.0f )
			return;
		if ( vr.Vibrate( hand, secs, hz, a ) )
			++m_sent;
		else
			++m_refused;
	}

	HapticsSettings m_settings;
	int m_lastHealth = -1;
	int m_lastDamage = 0;
	unsigned int m_shots = 0;
	unsigned int m_dry = 0;
	unsigned int m_meleeHits = 0;
	unsigned int m_hits = 0;
	unsigned int m_ticks = 0;
	unsigned int m_sent = 0;
	unsigned int m_refused = 0;
};

} // namespace sinvr
