// Where a frame's time goes, split by phase -- and by menu versus play.
//
// ---- WHY THIS EXISTS -----------------------------------------------------------
//
// Measured 2026-10-07: the main menu runs at ~31 fps with ~92% of frames
// reprojected by SteamVR, while gameplay in the same session runs at a steady
// 90. The eye passes cost ~3.4 ms either way, and nothing in the mod sleeps on
// the render thread. So ~26 ms of every menu frame is spent somewhere this
// project had no instrument for. The player feels it as the world "drifting"
// as they turn -- that is reprojection at a third of the display rate.
//
// A frame is cut into the phases the mod can see:
//
//   render     View_Render: the engine drawing both eyes (our stereo loop)
//   submit     handing the eye images to SteamVR
//   wait       WaitGetPoses: blocked until SteamVR wants the next frame
//   mirror     the desktop window's Present through DXVK
//   engine     everything else between one Present and the next -- the
//              engine's own frame outside View_Render: VGUI, sound, the
//              server tick, input, and any sleep or frame limiter
//
// They add up to the frame. Averages and worsts per heartbeat, separately for
// frames with a menu up and frames without, so the two can be compared from
// one run without anything to configure.
#pragma once

#include <windows.h>
#include "../../common/log.h"

namespace sinvr {

enum FramePhase
{
	kPhaseRender = 0,
	kPhaseDrain,       // LockSubmissionQueue: DXVK finishing the frame's commands
	kPhaseSubmit,      // the rest of the handoff: layout transitions, OpenVR Submit
	kPhaseWait,
	kPhaseMirror,
	kPhaseEngine,
	kPhaseCount,
};

class FrameTiming
{
public:
	static double Now()
	{
		static LARGE_INTEGER freq = {};
		if ( freq.QuadPart == 0 )
			QueryPerformanceFrequency( &freq );
		LARGE_INTEGER c;
		QueryPerformanceCounter( &c );
		return (double)c.QuadPart * 1000.0 / (double)freq.QuadPart;   // ms
	}

	// Which bucket the current frame lands in. Set once per frame by the
	// render hook, which is where menu state is known.
	void SetMenu( bool menu ) { m_menu = menu ? 1 : 0; }

	// The drain is measured INSIDE the submit window; the caller subtracts it
	// so the two phases do not overlap.
	void NoteDrain( double ms ) { m_drainThisFrame += ms; Add( kPhaseDrain, ms ); }
	double TakeDrain()
	{
		const double d = m_drainThisFrame;
		m_drainThisFrame = 0.0;
		return d;
	}

	void Add( FramePhase p, double ms )
	{
		if ( ms < 0.0 || ms > 1000.0 )
			return;
		if ( p != kPhaseEngine )
			m_accounted += ms;
		Bucket& b = m_bucket[m_menu];
		b.sum[p] += ms;
		if ( ms > b.max[p] )
			b.max[p] = ms;
	}

	// At the END of our Present hook: closes one frame. The engine phase is
	// whatever the frame took that the other phases did not account for.
	void EndFrame()
	{
		const double accountedMs = m_accounted;
		m_accounted = 0.0;
		const double now = Now();
		if ( m_lastEnd > 0.0 )
		{
			const double frame = now - m_lastEnd;
			if ( frame > 0.0 && frame < 1000.0 )
			{
				Bucket& b = m_bucket[m_menu];
				b.frameSum += frame;
				if ( frame > b.frameMax )
					b.frameMax = frame;
				++b.frames;
				Add( kPhaseEngine, frame - accountedMs );
			}
		}
		m_lastEnd = now;
	}

	// Heartbeat: one line per bucket that saw frames, then reset.
	void Report()
	{
		static const char* const names[] = { "play   ", "menu UP" };
		for ( int i = 1; i >= 0; --i )
		{
			Bucket& b = m_bucket[i];
			if ( b.frames == 0 )
				continue;
			const double n = (double)b.frames;
			Log( "frame time [%s]: %u frames, avg %.1f ms (%.0f fps), worst %.1f | "
				 "render %.1f (worst %.1f) | drain %.1f (%.1f) | submit %.1f (%.1f) | "
				 "wait %.1f (%.1f) | mirror %.1f (%.1f) | engine-other %.1f (%.1f)",
				 names[i], b.frames, b.frameSum / n, 1000.0 / ( b.frameSum / n ),
				 b.frameMax,
				 b.sum[kPhaseRender] / n, b.max[kPhaseRender],
				 b.sum[kPhaseDrain] / n, b.max[kPhaseDrain],
				 b.sum[kPhaseSubmit] / n, b.max[kPhaseSubmit],
				 b.sum[kPhaseWait] / n, b.max[kPhaseWait],
				 b.sum[kPhaseMirror] / n, b.max[kPhaseMirror],
				 b.sum[kPhaseEngine] / n, b.max[kPhaseEngine] );
			b = Bucket();
		}
	}

private:
	struct Bucket
	{
		double sum[kPhaseCount] = {};
		double max[kPhaseCount] = {};
		double frameSum = 0.0;
		double frameMax = 0.0;
		unsigned int frames = 0;
	};

	Bucket m_bucket[2];   // [1] = a menu was up
	int m_menu = 0;
	double m_lastEnd = 0.0;
	double m_accounted = 0.0;   // this frame's measured phases so far
	double m_drainThisFrame = 0.0;
};

inline FrameTiming& Timing()
{
	static FrameTiming t;
	return t;
}

} // namespace sinvr
