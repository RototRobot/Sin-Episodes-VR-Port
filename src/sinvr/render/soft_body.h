// A soft part of the body: a mass on a spring that turns its bone and squashes it.
//
// Started from the Tomb Raider: Legend VR mod's full-body guide, section 4, then
// loosened after a headset test ("settles too fast, too rigid, more up and down"):
//
//   * The push is softened. A game character reaches full speed in a tenth of a
//     second, which threw the mass at its limit and held it there: a stiff snap,
//     whatever the spring. The chest's acceleration is smoothed and compressed,
//     so a start, a stop and a step all land inside the spring's reach.
//   * Up and down reaches kUpRatio times as far as side to side, and is slower.
//   * It squashes: raised, it flattens and widens; dropped, it lengthens; pressed
//     to the chest, it spreads. Volume is kept.
//   * What hangs on the bone (Elexis's second bone) trails a little behind it, so
//     the surface ripples instead of moving as one piece.
//
// Limits are eased into (tanh): a hard stop looks like a jerk. A steady walk
// leaves no lean, and a snap turn or a teleport carries the mass along untouched.
#pragma once

#include <math.h>

namespace sinvr {

class SoftPart
{
public:
	static constexpr float kSideHz = 2.1f;
	static constexpr float kUpHz = 1.7f;
	static constexpr float kDamping = 0.17f;
	static constexpr float kUpRatio = 1.8f;    // vertical reach over sideways
	static constexpr float kSmooth = 0.05f;    // seconds, the chest's velocity
	static constexpr float kPush = 120.0f;     // units/s^2 the push levels off at
	static constexpr float kTrailHz = 3.4f, kTrailDamping = 0.25f, kTrail = 0.6f;

	void Reset() { m_have = false; m_still = true; }

	// pivot, tip: where the joint and the mass sit at rest, world. `jump` marks a
	// frame the body was put somewhere else rather than moving there. `squish` is
	// the most it changes length by, 0..0.5.
	void Update( const float pivot[3], const float tip[3], float dt, bool jump, float limitDeg,
				 float squish, float shown = 1.0f )
	{
		m_shown = shown;
		float d[3], len = 0.0f, step2 = 0.0f;
		for ( int k = 0; k < 3; ++k )
		{
			d[k] = tip[k] - pivot[k];
			len += d[k] * d[k];
			const float s = tip[k] - m_last[k];
			step2 += s * s;
			m_pivot[k] = pivot[k];
			m_tip[k] = tip[k];
		}
		len = sqrtf( len );
		if ( !( dt > 0.0f ) && m_have )
			return;
		if ( !m_have || dt > 0.25f || limitDeg <= 0.0f || len < 0.1f || step2 > 12.0f * 12.0f )
		{
			for ( int k = 0; k < 3; ++k )
			{
				m_last[k] = tip[k];
				m_off[k] = m_vel[k] = m_chest[k] = m_smooth[k] = m_trail[k] = m_trailVel[k] = 0.0f;
			}
			m_have = true;
			m_still = true;
			return;
		}
		for ( int k = 0; k < 3; ++k )
		{
			if ( !jump )
				m_chest[k] = ( tip[k] - m_last[k] ) / dt;
			m_last[k] = tip[k];
		}
		const float side = len * tanf( limitDeg * 0.01745329252f );
		const float reach[3] = { side, side, side * kUpRatio };
		const int n = (int)ceilf( dt * 240.0f );
		const float h = dt / (float)n;
		const float ks = 1.0f - expf( -h / kSmooth );
		for ( int q = 0; q < n; ++q )
		{
			float acc[3], a2 = 0.0f, r2 = 0.0f;
			for ( int k = 0; k < 3; ++k )
			{
				const float dv = ( m_chest[k] - m_smooth[k] ) * ks;
				m_smooth[k] += dv;
				acc[k] = dv / h;
				a2 += acc[k] * acc[k];
				r2 += m_off[k] * m_off[k] / ( reach[k] * reach[k] );
			}
			const float a = sqrtf( a2 ), r = sqrtf( r2 );
			const float push = a > 1e-3f ? kPush * tanhf( a / kPush ) / a : 1.0f;
			float stiff = r > 1.0f ? 1.0f + 0.6f * ( r - 1.0f ) : 1.0f;   // gently, past its reach
			stiff = stiff > 4.0f ? 4.0f : stiff;
			for ( int k = 0; k < 3; ++k )
			{
				const float w = 6.2831853f * ( k == 2 ? kUpHz : kSideHz );
				m_vel[k] += ( -acc[k] * push - w * w * stiff * m_off[k] -
							  2.0f * kDamping * w * m_vel[k] ) * h;
				m_off[k] += m_vel[k] * h;
				const float t = 6.2831853f * kTrailHz;
				m_trailVel[k] += ( t * t * ( m_off[k] - m_trail[k] ) -
								   2.0f * kTrailDamping * t * m_trailVel[k] ) * h;
				m_trail[k] += m_trailVel[k] * h;
			}
		}
		float hang[3];
		for ( int k = 0; k < 3; ++k )
			hang[k] = m_off[k] + kTrail * ( m_trail[k] - m_off[k] );
		// The amount is how much of the movement is SHOWN: a stiffer spring would look
		// like other tissue, not like less of it.
		Shape( d, m_off, reach, squish * m_shown, m_lin[0], m_arm[0], m_deg[0] );
		Shape( d, hang, reach, squish * m_shown, m_lin[1], m_arm[1], m_deg[1] );
		m_still = false;
	}

	// Moves a world bone. `hangs`: a bone hanging on the soft one, not itself.
	void Apply( float m[3][4], bool hangs ) const
	{
		if ( m_still )
			return;
		// About the joint, but squashed about the mass's own height and side.
		const float ( *L )[3] = m_lin[hangs ? 1 : 0];
		for ( int col = 0; col < 4; ++col )
		{
			float v[3], o[3];
			for ( int k = 0; k < 3; ++k )
				v[k] = m[k][col] - ( col == 3 ? m_tip[k] : 0.0f );
			for ( int k = 0; k < 3; ++k )
				o[k] = L[k][0] * v[0] + L[k][1] * v[1] + L[k][2] * v[2];
			for ( int k = 0; k < 3; ++k )
				m[k][col] = o[k] + ( col == 3 ? m_pivot[k] + m_arm[hangs ? 1 : 0][k] : 0.0f );
		}
	}
	void Lift( float z ) { m_pivot[2] += z; m_tip[2] += z; }
	float Degrees() const { return m_still ? 0.0f : m_deg[0]; }

private:
	// The turn and squash for one offset: m_lin = R * S, and where the mass ends up.
	void Shape( const float d[3], const float off[3], const float reach[3], float squish,
				float L[3][3], float to[3], float& deg ) const
	{
		float e[3], u[3];
		for ( int k = 0; k < 3; ++k )
		{
			u[k] = tanhf( off[k] / reach[k] );
			e[k] = m_shown * reach[k] * u[k];
		}
		// The turn that points the joint at the mass.
		float t[3] = { d[0] + e[0], d[1] + e[1], d[2] + e[2] };
		const float c[3] = { d[1] * t[2] - d[2] * t[1], d[2] * t[0] - d[0] * t[2], d[0] * t[1] - d[1] * t[0] };
		const float s = sqrtf( c[0] * c[0] + c[1] * c[1] + c[2] * c[2] );
		const float a = atan2f( s, d[0] * t[0] + d[1] * t[1] + d[2] * t[2] );
		deg = a / 0.01745329252f;
		const float ax[3] = { s > 1e-6f ? c[0] / s : 0.0f, s > 1e-6f ? c[1] / s : 0.0f, s > 1e-6f ? c[2] / s : 1.0f };
		const float ca = cosf( a ), sa = sinf( a );
		float R[3][3];
		for ( int i = 0; i < 3; ++i )
			for ( int j = 0; j < 3; ++j )
				R[i][j] = ax[i] * ax[j] * ( 1.0f - ca ) + ( i == j ? ca : 0.0f );
		R[0][1] -= ax[2] * sa; R[0][2] += ax[1] * sa; R[1][0] += ax[2] * sa;
		R[1][2] -= ax[0] * sa; R[2][0] -= ax[1] * sa; R[2][1] += ax[0] * sa;

		// The squash, along: out from the chest (level), up, and across.
		const float dl = sqrtf( d[0] * d[0] + d[1] * d[1] );
		const float f[3] = { dl > 0.01f ? d[0] / dl : 1.0f, dl > 0.01f ? d[1] / dl : 0.0f, 0.0f };
		const float g[3] = { -f[1], f[0], 0.0f };
		const float su = 1.0f - squish * u[2];
		const float sf = 1.0f + squish * tanhf( ( off[0] * f[0] + off[1] * f[1] ) / reach[0] );
		// Volume kept: what one way loses the other two share.
		const float sz = su / sqrtf( sf ), so = sf / sqrtf( su ), sg = 1.0f / sqrtf( su * sf );
		float S[3][3];
		for ( int i = 0; i < 3; ++i )
			for ( int j = 0; j < 3; ++j )
				S[i][j] = so * f[i] * f[j] + sg * g[i] * g[j] + ( i == 2 && j == 2 ? sz : 0.0f );
		for ( int i = 0; i < 3; ++i )
			for ( int j = 0; j < 3; ++j )
				L[i][j] = R[i][0] * S[0][j] + R[i][1] * S[1][j] + R[i][2] * S[2][j];
		// The mass, from the joint: its depth grows with `so`, its height stays.
		const float arm[3] = { d[0] * so, d[1] * so, d[2] };
		for ( int i = 0; i < 3; ++i )
			to[i] = R[i][0] * arm[0] + R[i][1] * arm[1] + R[i][2] * arm[2];
	}

	bool m_have = false, m_still = true;
	float m_shown = 1.0f;
	float m_last[3] = {}, m_chest[3] = {}, m_smooth[3] = {};
	float m_off[3] = {}, m_vel[3] = {}, m_trail[3] = {}, m_trailVel[3] = {};
	float m_pivot[3] = {}, m_tip[3] = {};
	float m_lin[2][3][3] = {}, m_arm[2][3] = {}, m_deg[2] = {};
};

// How much: body_soft_amount. High is what was tuned in the headset for the chest.
enum { kSoftOff = 0, kSoftLow, kSoftMedium, kSoftHigh, kSoftUltra, kSoftAmounts };

// One glute: a weight on a spring, moved by the hips and, partly, by its own thigh, so a
// step lifts its own side. From GLUTE_SOFT_BODY_GUIDE.md of the Tomb Raider: Legend VR
// mod, whose tables these are, in units instead of centimetres. It gives an offset; the
// skin's own shares of the bone (blade_vr.h, AddGlutes) do the falloff.
class GlutePart
{
public:
	struct Amount { float hz, damping, gain, maxLag, limit, side, up, back, inward, upSpeed, upDamping, stride, big; };
	static const Amount& Of( int amount )
	{
		constexpr float cm = 1.0f / 2.54f;
		static const Amount a[kSoftAmounts] = {
			{ 3.5f, 0.49f, 0.0f, 1.3f * cm, 0.9f * cm, 0.45f, 0.93f, 0.02f, 0.12f, 1.73f, 1.41f, 0.47f, 2.0f * cm },
			{ 3.5f, 0.49f, 0.28f, 1.3f * cm, 0.9f * cm, 0.45f, 0.93f, 0.02f, 0.12f, 1.73f, 1.41f, 0.47f, 2.0f * cm },
			{ 3.35f, 0.33f, 0.45f, 4.4f * cm, 1.35f * cm, 0.62f, 0.93f, 1.0f, 0.5f, 1.35f, 1.4f, 0.75f, 2.0f * cm },
			{ 3.2f, 0.29f, 0.66f, 4.4f * cm, 2.0f * cm, 0.74f, 0.93f, 1.0f, 0.5f, 1.35f, 1.4f, 0.8f, 2.0f * cm },
			{ 3.2f, 0.29f, 0.83f, 4.4f * cm, 2.5f * cm, 0.74f, 0.93f, 1.0f, 0.5f, 1.35f, 1.4f, 0.8f, 2.0f * cm } };
		return a[amount < 0 ? 0 : amount >= kSoftAmounts ? kSoftAmounts - 1 : amount];
	}

	void Reset() { m_have = false; m_out[0] = m_out[1] = m_out[2] = 0.0f; }
	const float* Offset() const { return m_out; }

	// `onHips`, `onThigh`: its place at rest, carried by each, world. `left`, `back`: the
	// hips' own directions, level. `jump`: put elsewhere, not moved there.
	void Update( const float onHips[3], const float onThigh[3], const float left[3], const float back[3], float dt,
				 bool jump, int amount )
	{
		const Amount& a = Of( amount );
		float at[3], step2 = 0.0f;
		for ( int k = 0; k < 3; ++k )
		{
			at[k] = onHips[k] + ( onThigh[k] - onHips[k] ) * a.stride;
			step2 += ( at[k] - m_last[k] ) * ( at[k] - m_last[k] );
		}
		if ( !( dt > 0.0f ) && m_have )
			return;
		if ( !m_have || dt > 0.25f || amount <= kSoftOff || step2 > 20.0f * 20.0f )
		{
			for ( int k = 0; k < 3; ++k )
			{
				m_last[k] = at[k];
				m_lag[k] = m_vel[k] = m_carrier[k] = m_smooth[k] = m_out[k] = 0.0f;
			}
			m_have = true;
			m_fresh = true;
			return;
		}
		for ( int k = 0; k < 3; ++k )
		{
			if ( !jump )
				m_carrier[k] = ( at[k] - m_last[k] ) / dt;
			if ( m_fresh )
				m_smooth[k] = m_carrier[k];       // already on the move: no start to feel
			m_last[k] = at[k];
		}
		m_fresh = false;
		const int n = (int)ceilf( dt * 480.0f );
		const float h = dt / (float)n, ease = 1.0f - expf( -h / 0.025f );
		for ( int q = 0; q < n; ++q )
		{
			const float r = sqrtf( m_lag[0] * m_lag[0] + m_lag[1] * m_lag[1] + m_lag[2] * m_lag[2] ) / a.maxLag;
			const float past = r > 1.0f ? ( r < 1.5f ? ( r - 1.0f ) * 2.0f : 1.0f ) : 0.0f;
			for ( int k = 0; k < 3; ++k )
			{
				const float dv = ( m_carrier[k] - m_smooth[k] ) * ease;
				m_smooth[k] += dv;
				const float w = 6.2831853f * a.hz * ( k == 2 ? a.upSpeed : 1.0f );
				float z = a.damping * ( k == 2 ? a.upDamping : 1.0f );
				if ( m_vel[k] * m_lag[k] > 0.0f )
					z += past;                        // outward, beyond its reach
				m_vel[k] += ( -w * w * ( 1.0f + 5.0f * past ) * m_lag[k] - 2.0f * z * w * m_vel[k] ) * h - dv;
				m_lag[k] += m_vel[k] * h;
			}
		}
		// What is shown of it.
		const float l = sqrtf( m_lag[0] * m_lag[0] + m_lag[1] * m_lag[1] + m_lag[2] * m_lag[2] );
		const float soft = l > 1e-4f ? a.maxLag * tanhf( l / a.maxLag ) / l : 1.0f;
		const float ramp = a.big < 0.6f * a.maxLag ? a.big : 0.6f * a.maxLag;
		float big = l * soft / ramp;
		big = big > 1.0f ? 1.0f : big;
		big = big * big * ( 3.0f - 2.0f * big );
		// A big movement shows more, but the amount still says how much of all of it.
		const float gain = a.gain * ( 1.0f + 0.35f * big );
		const auto Share = [&]( float s ) { return s + ( 1.0f - s ) * big * 0.5f; };
		const float ls = ( m_lag[0] * left[0] + m_lag[1] * left[1] ) * soft * gain * Share( a.side );
		float lb = ( m_lag[0] * back[0] + m_lag[1] * back[1] ) * soft * gain * Share( a.back );
		lb = lb < 0.0f ? lb * a.inward : lb;
		float o[3] = { left[0] * ls + back[0] * lb, left[1] * ls + back[1] * lb, m_lag[2] * soft * gain * Share( a.up ) };
		const float m = sqrtf( o[0] * o[0] + o[1] * o[1] + o[2] * o[2] );
		const float cap = m > 1e-4f ? a.limit * tanhf( m / a.limit ) / m : 1.0f;
		for ( int k = 0; k < 3; ++k )
			m_out[k] = o[k] * cap;
	}

private:
	bool m_have = false, m_fresh = false;
	float m_last[3] = {}, m_lag[3] = {}, m_vel[3] = {}, m_carrier[3] = {}, m_smooth[3] = {}, m_out[3] = {};
};

} // namespace sinvr
