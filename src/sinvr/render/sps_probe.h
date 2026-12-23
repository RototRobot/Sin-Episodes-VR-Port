// Single-pass stereo, phase 0: two measurements (PERFORMANCE_PLAN.md, G).
// Both cost nothing unless switched on in sinvr.cfg.
//
//  perf_profile  A sampling profiler. About 1000 times a second the render
//                thread and DXVK's worker threads (dxvk-cs, dxvk-submit,
//                dxvk-queue) are paused for a few microseconds and their
//                instruction pointer is read. Reported per phase of the frame
//                (eye 0, eye 1, scope, our overlays, everything else) and per
//                module, plus the hottest addresses. This says where the CPU
//                time goes -- engine, client, DXVK's D3D9 front end, or us --
//                and so what a single pass would actually save.
//
//  sps_probe     An eye-difference trace. One frame's two eye passes are
//                recorded draw by draw, matched up, and every shader constant
//                register that differs between the eyes for the same draw is
//                reported: those are what a single pass must set per eye.
//                Also the frame's structure -- which render targets it draws
//                into, in what order, which of them come out identical in both
//                eyes (could be drawn once), and every copy of the screen
//                (refraction, post-processing).
//
// Neither changes what is drawn.
#pragma once

#include <windows.h>
#include <d3d9.h>
#include <tlhelp32.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "../../common/log.h"
#include "../hooks/vtable_hook.h"

namespace sinvr {

// ============================================================================
// Frame phase, written by the render thread (RenderBothEyes), read by the
// sampler while that thread is paused.
// ============================================================================
enum PerfPhase
{
	kPerfOther = 0,
	kPerfEye0,
	kPerfEye1,
	kPerfScope,
	kPerfOverlay,
	kPerfPhaseCount
};
inline volatile LONG g_perfPhase = kPerfOther;

inline const char* PerfPhaseName( int p )
{
	static const char* const n[kPerfPhaseCount] = { "outside eye passes", "eye 0 pass",
													"eye 1 pass", "scope pass",
													"our overlays+capture" };
	return ( p >= 0 && p < kPerfPhaseCount ) ? n[p] : "?";
}

// ============================================================================
// The sampling profiler
// ============================================================================
class FrameProfiler
{
public:
	static constexpr int kMaxModules = 384;   // the last slot is "no module"
	static constexpr int kMaxThreads = 6;     // slot 0 is the render thread
	static constexpr int kHotSize = 8192;

	// Idempotent. Called from the heartbeat once the render thread is known.
	void Start( DWORD renderTid )
	{
		if ( m_thread || !renderTid )
			return;
		m_renderTid = renderTid;
		m_lastReport = GetTickCount();
		m_thread = CreateThread( nullptr, 0, &FrameProfiler::ThreadMain, this, 0, nullptr );
		if ( m_thread )
			Log( "perf profile: ON -- sampling the render thread and DXVK's threads about "
				 "1000x a second" );
		else
			LogWarn( "perf profile: could not start the sampling thread" );
	}

	bool Running() const { return m_thread != nullptr; }

	// Heartbeat thread. Logs and resets every `seconds`.
	void Report( int seconds )
	{
		if ( !m_thread )
			return;
		const DWORD now = GetTickCount();
		if ( seconds < 5 )
			seconds = 5;
		if ( (int)( now - m_lastReport ) < seconds * 1000 )
			return;
		const double span = ( now - m_lastReport ) / 1000.0;
		m_lastReport = now;

		// Snapshot, then reset. The sampler keeps writing meanwhile; losing a
		// handful of samples to that race does not change a percentage.
		static unsigned int phaseMod[kPerfPhaseCount][kMaxModules];
		static unsigned int phaseTotal[kPerfPhaseCount];
		memcpy( phaseMod, (const void*)m_phaseMod, sizeof( phaseMod ) );
		memcpy( phaseTotal, (const void*)m_phaseTotal, sizeof( phaseTotal ) );
		memset( (void*)m_phaseMod, 0, sizeof( phaseMod ) );
		memset( (void*)m_phaseTotal, 0, sizeof( phaseTotal ) );

		unsigned int renderTotal = 0;
		for ( int p = 0; p < kPerfPhaseCount; ++p )
			renderTotal += phaseTotal[p];
		Log( "perf profile: %.0f s, render thread %u samples (%.0f/s)%s", span, renderTotal,
			 renderTotal / ( span > 0.0 ? span : 1.0 ),
			 renderTotal ? "" : " -- no samples, is the render thread running?" );
		if ( renderTotal )
		{
			for ( int p = 0; p < kPerfPhaseCount; ++p )
			{
				if ( !phaseTotal[p] )
					continue;
				char line[640];
				int len = _snprintf_s( line, sizeof( line ), _TRUNCATE, "perf profile:   %-21s %5.1f%% |",
									   PerfPhaseName( p ), 100.0 * phaseTotal[p] / renderTotal );
				len = AppendTopModules( line, sizeof( line ), len, phaseMod[p], phaseTotal[p], 8 );
				Log( "%s", line );
			}
		}
		ReportHot( m_hotEye, "perf profile: hottest in the eye + scope passes (render thread):" );

		const int nt = m_threadCount;
		for ( int i = 1; i < nt; ++i )
		{
			Tracked& t = m_threads[i];
			static unsigned int mods[kMaxModules];
			memcpy( mods, (const void*)t.perMod, sizeof( mods ) );
			memset( (void*)t.perMod, 0, sizeof( mods ) );
			const unsigned int total = t.total;
			t.total = 0;
			if ( !total )
				continue;
			unsigned int wait = 0;
			for ( int m = 0; m < m_modCount && m < kMaxModules - 1; ++m )
				if ( m_mods[m].system )
					wait += mods[m];
			char line[640];
			int len = _snprintf_s( line, sizeof( line ), _TRUNCATE,
								   "perf profile: thread %-12s busy %4.1f%% (ntdll/kernel %.1f%%) |",
								   t.name, 100.0 * ( total - wait ) / total, 100.0 * wait / total );
			len = AppendTopModules( line, sizeof( line ), len, mods, total, 7 );
			Log( "%s", line );
		}
		ReportHot( m_hotCs, "perf profile: hottest in dxvk-cs:" );
	}

private:
	struct ModuleRange
	{
		uintptr_t base;
		uintptr_t end;
		char name[40];
		bool system;   // ntdll / kernel: for a worker thread, mostly waiting
	};
	struct Tracked
	{
		DWORD tid;
		HANDLE h;
		char name[24];
		bool isCs;
		volatile unsigned int total;
		volatile unsigned int perMod[kMaxModules];
	};
	struct HotEntry
	{
		uint32_t key;
		uint32_t count;
	};

	static DWORD WINAPI ThreadMain( void* self )
	{
		static_cast<FrameProfiler*>( self )->Loop();
		return 0;
	}

	void Loop()
	{
		SetThreadPriority( GetCurrentThread(), THREAD_PRIORITY_HIGHEST );
		// CREATE_WAITABLE_TIMER_HIGH_RESOLUTION (Windows 10 1803+); a plain
		// timer otherwise, which is as fine as the system timer resolution.
		HANDLE timer = CreateWaitableTimerExW( nullptr, nullptr, 0x00000002, TIMER_ALL_ACCESS );
		if ( !timer )
			timer = CreateWaitableTimerW( nullptr, FALSE, nullptr );
		if ( timer )
		{
			LARGE_INTEGER due;
			due.QuadPart = -10000;   // 1 ms
			SetWaitableTimer( timer, &due, 1, nullptr, nullptr, FALSE );
		}
		unsigned int tick = 0;
		for ( ;; )
		{
			if ( timer )
				WaitForSingleObject( timer, 50 );
			else
				Sleep( 1 );
			// Module and thread lists are refreshed here, on this thread, and
			// never while another thread is suspended: both take loader / heap
			// locks a suspended thread might be holding.
			if ( ( tick++ % 2000 ) == 0 )
			{
				RefreshModules();
				RefreshThreads();
			}
			const int nt = m_threadCount;
			for ( int i = 0; i < nt; ++i )
			{
				Tracked& t = m_threads[i];
				if ( !t.h )
					continue;
				CONTEXT c;
				c.ContextFlags = CONTEXT_CONTROL;
				if ( SuspendThread( t.h ) == (DWORD)-1 )
					continue;
				const LONG phase = ( i == 0 ) ? g_perfPhase : 0;
				const BOOL ok = GetThreadContext( t.h, &c );
				ResumeThread( t.h );
				// Nothing that can take a lock happens between the two.
				if ( ok )
					Attribute( i, ( phase >= 0 && phase < kPerfPhaseCount ) ? phase : 0,
							   (uintptr_t)c.Eip );
			}
		}
	}

	int FindModule( uintptr_t a ) const
	{
		const int n = m_modCount;
		for ( int i = 0; i < n; ++i )
			if ( a >= m_mods[i].base && a < m_mods[i].end )
				return i;
		return -1;
	}

	void Attribute( int ti, int phase, uintptr_t eip )
	{
		const int m = FindModule( eip );
		const int mi = ( m < 0 || m >= kMaxModules - 1 ) ? kMaxModules - 1 : m;
		Tracked& t = m_threads[ti];
		if ( ti == 0 )
		{
			++m_phaseMod[phase][mi];
			++m_phaseTotal[phase];
			if ( m >= 0 && mi == m && ( phase == kPerfEye0 || phase == kPerfEye1 || phase == kPerfScope ) )
				HotAdd( m_hotEye, m, (uint32_t)( eip - m_mods[m].base ) );
		}
		else
		{
			++t.total;
			++t.perMod[mi];
			if ( t.isCs && m >= 0 && mi == m && !m_mods[m].system )
				HotAdd( m_hotCs, m, (uint32_t)( eip - m_mods[m].base ) );
		}
	}

	static void HotAdd( HotEntry* table, int module, uint32_t rva )
	{
		const uint32_t key = ( (uint32_t)( module + 1 ) << 24 ) | ( ( rva >> 4 ) & 0xFFFFFF );
		uint32_t h = key * 2654435761u;
		for ( int probe = 0; probe < 32; ++probe )
		{
			HotEntry& e = table[( h + probe ) & ( kHotSize - 1 )];
			if ( e.key == key )
			{
				++e.count;
				return;
			}
			if ( e.key == 0 )
			{
				e.key = key;
				e.count = 1;
				return;
			}
		}
	}

	void ReportHot( HotEntry* table, const char* title )
	{
		// Top 30 by count; the table is reset afterwards.
		static HotEntry snap[kHotSize];
		memcpy( snap, table, sizeof( snap ) );
		memset( table, 0, sizeof( HotEntry ) * kHotSize );
		uint64_t total = 0;
		for ( int i = 0; i < kHotSize; ++i )
			total += snap[i].count;
		if ( !total )
			return;
		Log( "%s", title );
		char line[512];
		int len = 0;
		line[0] = 0;
		for ( int rank = 0; rank < 30; ++rank )
		{
			int best = -1;
			for ( int i = 0; i < kHotSize; ++i )
				if ( snap[i].count && ( best < 0 || snap[i].count > snap[best].count ) )
					best = i;
			if ( best < 0 )
				break;
			const int module = (int)( snap[best].key >> 24 ) - 1;
			const uint32_t rva = ( snap[best].key & 0xFFFFFF ) << 4;
			len += _snprintf_s( line + len, sizeof( line ) - len, _TRUNCATE, "  %s+0x%06X %.1f%%",
								( module >= 0 && module < m_modCount ) ? m_mods[module].name : "?",
								rva, 100.0 * snap[best].count / (double)total );
			snap[best].count = 0;
			if ( rank % 4 == 3 )
			{
				Log( "perf profile:  %s", line );
				len = 0;
				line[0] = 0;
			}
		}
		if ( len )
			Log( "perf profile:  %s", line );
	}

	int AppendTopModules( char* line, size_t cap, int len, const unsigned int* mods,
						  unsigned int total, int count ) const
	{
		static bool used[kMaxModules];
		memset( used, 0, sizeof( used ) );
		unsigned int shown = 0;
		for ( int k = 0; k < count; ++k )
		{
			int best = -1;
			for ( int m = 0; m < kMaxModules; ++m )
				if ( !used[m] && mods[m] && ( best < 0 || mods[m] > mods[best] ) )
					best = m;
			if ( best < 0 )
				break;
			used[best] = true;
			shown += mods[best];
			const char* name = ( best < m_modCount && best < kMaxModules - 1 ) ? m_mods[best].name
																			 : "(no module)";
			len += _snprintf_s( line + len, cap - len, _TRUNCATE, " %s %.1f%%", name,
								100.0 * mods[best] / total );
		}
		if ( shown < total )
			len += _snprintf_s( line + len, cap - len, _TRUNCATE, " | rest %.1f%%",
								100.0 * ( total - shown ) / total );
		return len;
	}

	void RefreshModules()
	{
		HANDLE snap = CreateToolhelp32Snapshot( TH32CS_SNAPMODULE, GetCurrentProcessId() );
		if ( snap == INVALID_HANDLE_VALUE )
			return;
		MODULEENTRY32W me;
		me.dwSize = sizeof( me );
		for ( BOOL ok = Module32FirstW( snap, &me ); ok; ok = Module32NextW( snap, &me ) )
		{
			const uintptr_t base = (uintptr_t)me.modBaseAddr;
			bool known = false;
			for ( int i = 0; i < m_modCount; ++i )
				if ( m_mods[i].base == base )
					known = true;
			if ( known || m_modCount >= kMaxModules - 1 )
				continue;
			ModuleRange& r = m_mods[m_modCount];
			r.base = base;
			r.end = base + me.modBaseSize;
			WideCharToMultiByte( CP_ACP, 0, me.szModule, -1, r.name, (int)sizeof( r.name ), nullptr,
								 nullptr );
			r.name[sizeof( r.name ) - 1] = 0;
			r.system = _stricmp( r.name, "ntdll.dll" ) == 0 || _stricmp( r.name, "kernel32.dll" ) == 0 ||
					   _stricmp( r.name, "kernelbase.dll" ) == 0 || _stricmp( r.name, "win32u.dll" ) == 0;
			MemoryBarrier();
			++m_modCount;
		}
		CloseHandle( snap );
	}

	void RefreshThreads()
	{
		using GetDescFn = HRESULT( WINAPI* )( HANDLE, PWSTR* );
		static GetDescFn getDesc = reinterpret_cast<GetDescFn>(
			GetProcAddress( GetModuleHandleW( L"kernel32.dll" ), "GetThreadDescription" ) );
		if ( m_threadCount == 0 )
		{
			Tracked& r = m_threads[0];
			r.tid = m_renderTid;
			r.h = OpenThread( THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION,
							  FALSE, m_renderTid );
			strcpy_s( r.name, "render" );
			MemoryBarrier();
			m_threadCount = 1;
		}
		HANDLE snap = CreateToolhelp32Snapshot( TH32CS_SNAPTHREAD, 0 );
		if ( snap == INVALID_HANDLE_VALUE )
			return;
		const DWORD pid = GetCurrentProcessId();
		const DWORD self = GetCurrentThreadId();
		THREADENTRY32 te;
		te.dwSize = sizeof( te );
		for ( BOOL ok = Thread32First( snap, &te ); ok && m_threadCount < kMaxThreads;
			  ok = Thread32Next( snap, &te ) )
		{
			if ( te.th32OwnerProcessID != pid || te.th32ThreadID == self || te.th32ThreadID == m_renderTid )
				continue;
			bool known = false;
			for ( int i = 0; i < m_threadCount; ++i )
				if ( m_threads[i].tid == te.th32ThreadID )
					known = true;
			if ( known || !getDesc )
				continue;
			HANDLE h = OpenThread( THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT |
									   THREAD_QUERY_LIMITED_INFORMATION,
								   FALSE, te.th32ThreadID );
			if ( !h )
				continue;
			char name[24] = {};
			PWSTR wide = nullptr;
			if ( SUCCEEDED( getDesc( h, &wide ) ) && wide )
			{
				WideCharToMultiByte( CP_ACP, 0, wide, -1, name, (int)sizeof( name ), nullptr, nullptr );
				name[sizeof( name ) - 1] = 0;
				LocalFree( wide );
			}
			const bool want = strcmp( name, "dxvk-cs" ) == 0 || strcmp( name, "dxvk-submit" ) == 0 ||
							  strcmp( name, "dxvk-queue" ) == 0;
			if ( !want )
			{
				CloseHandle( h );
				continue;
			}
			Tracked& t = m_threads[m_threadCount];
			t.tid = te.th32ThreadID;
			t.h = h;
			strcpy_s( t.name, name );
			t.isCs = strcmp( name, "dxvk-cs" ) == 0;
			MemoryBarrier();
			++m_threadCount;
			Log( "perf profile: sampling DXVK thread %s (tid %lu)", name, te.th32ThreadID );
		}
		CloseHandle( snap );
	}

	HANDLE m_thread = nullptr;
	DWORD m_renderTid = 0;
	DWORD m_lastReport = 0;
	ModuleRange m_mods[kMaxModules] = {};
	volatile int m_modCount = 0;
	Tracked m_threads[kMaxThreads] = {};
	volatile int m_threadCount = 0;
	volatile unsigned int m_phaseMod[kPerfPhaseCount][kMaxModules] = {};
	volatile unsigned int m_phaseTotal[kPerfPhaseCount] = {};
	HotEntry m_hotEye[kHotSize] = {};
	HotEntry m_hotCs[kHotSize] = {};
};

inline FrameProfiler g_frameProfiler;

// ============================================================================
// The eye-difference trace
// ============================================================================
class StereoTrace
{
public:
	static constexpr int kVsRegs = 96;
	static constexpr int kPsRegs = 32;
	static constexpr int kMaxDraws = 4096;
	static constexpr int kMaxSegs = 128;
	static constexpr int kMaxCopies = 32;
	static constexpr int kMapSize = 16384;   // power of two, > 2 * kMaxDraws
	static constexpr int kMaxTraces = 6;
	static constexpr DWORD kIntervalMs = 30000;

	void SetEnabled( bool on ) { m_enabled = on; }
	bool Recording() const { return m_state == kRecEye0 || m_state == kRecEye1; }

	// Heartbeat thread: one trace every 30 s of play, up to six.
	void HeartbeatTick( bool playing )
	{
		if ( !m_enabled || !playing || m_done >= kMaxTraces )
			return;
		const DWORD now = GetTickCount();
		if ( m_lastArm == 0 )
			m_lastArm = now - kIntervalMs + 10000;   // the first one 10 s in
		if ( (int)( now - m_lastArm ) >= (int)kIntervalMs )
		{
			if ( InterlockedCompareExchange( &m_state, kArmed, kIdle ) == kIdle )
				m_lastArm = now;
		}
	}

	// Render thread, RenderBothEyes: right around the engine's own pass, so
	// our overlays, the scope pass and the eye captures are not in it.
	void BeginEyePass( int eye, IDirect3DDevice9* device )
	{
		if ( eye == 0 )
		{
			if ( m_state == kBetween )
				m_state = kIdle;   // eye 1 never came: give up on this one
			if ( m_state != kArmed || !device || !Allocate() )
				return;
			ResetEye( 0 );
			m_n0 = 0;
			m_nCopies = 0;
			m_segCount = 0;
			memset( m_stat, 0, sizeof( m_stat ) );
			m_examples = 0;
			m_bbW = m_bbH = 0;
			IDirect3DSurface9* bb = nullptr;
			if ( SUCCEEDED( device->GetBackBuffer( 0, 0, D3DBACKBUFFER_TYPE_MONO, &bb ) ) && bb )
			{
				D3DSURFACE_DESC d;
				if ( SUCCEEDED( bb->GetDesc( &d ) ) )
				{
					m_bbW = d.Width;
					m_bbH = d.Height;
				}
				m_bb = bb;
				bb->Release();
			}
			m_curRt = (void*)1;   // forces a first segment
			m_state = kRecEye0;
		}
		else if ( eye == 1 && m_state == kBetween )
		{
			ResetEye( 1 );
			m_curRt = (void*)1;
			m_state = kRecEye1;
		}
	}

	void EndEyePass( int eye )
	{
		if ( eye == 0 && m_state == kRecEye0 )
			m_state = kBetween;
		else if ( eye == 1 && m_state == kRecEye1 )
		{
			Analyze();
			++m_done;
			m_state = kIdle;
		}
	}

	// From the draw detours, only while Recording().
	void OnDraw( IDirect3DDevice9* dev, int kind, UINT primType, UINT a, UINT b, UINT c,
				 const char* material )
	{
		IDirect3DVertexBuffer9* vb = nullptr;
		UINT off = 0, stride = 0;
		dev->GetStreamSource( 0, &vb, &off, &stride );
		IDirect3DIndexBuffer9* ib = nullptr;
		dev->GetIndices( &ib );
		IDirect3DVertexShader9* vs = nullptr;
		dev->GetVertexShader( &vs );
		IDirect3DPixelShader9* ps = nullptr;
		dev->GetPixelShader( &ps );
		IDirect3DBaseTexture9* t0 = nullptr;
		dev->GetTexture( 0, &t0 );
		IDirect3DSurface9* rt = nullptr;
		dev->GetRenderTarget( 0, &rt );
		D3DVIEWPORT9 vp = {};
		dev->GetViewport( &vp );
		// Identity only: no reference is kept.
		if ( vb ) vb->Release();
		if ( ib ) ib->Release();
		if ( vs ) vs->Release();
		if ( ps ) ps->Release();
		if ( t0 ) t0->Release();
		if ( rt ) rt->Release();

		const int eye = m_state == kRecEye0 ? 0 : 1;
		const bool ff = vs == nullptr;
		const bool up = kind >= 2;

		// A new segment on a new colour target or viewport.
		if ( rt != m_curRt || vp.X != m_curVp.X || vp.Y != m_curVp.Y || vp.Width != m_curVp.Width ||
			 vp.Height != m_curVp.Height )
		{
			m_curRt = rt;
			m_curVp = vp;
			if ( eye == 0 && m_segCount < kMaxSegs )
			{
				Seg& s = m_segs[m_segCount++];
				memset( &s, 0, sizeof( s ) );
				s.rt = rt;
				s.isBackbuffer = rt == m_bb;
				if ( rt )
				{
					D3DSURFACE_DESC d;
					if ( SUCCEEDED( rt->GetDesc( &d ) ) )
					{
						s.w = d.Width;
						s.h = d.Height;
						s.ms = (UINT)d.MultiSampleType;
						s.fmt = (UINT)d.Format;
					}
				}
				s.vp = vp;
				CopyName( s.material, sizeof( s.material ), material );
			}
			m_curSeg = eye == 0 ? m_segCount - 1 : -1;
			m_curScreenSized = false;
			if ( rt )
			{
				D3DSURFACE_DESC d;
				if ( SUCCEEDED( rt->GetDesc( &d ) ) )
					m_curScreenSized = d.Width == m_bbW && d.Height == m_bbH;
			}
		}

		uint32_t sig = 2166136261u;
		const uint32_t parts[] = { (uint32_t)(uintptr_t)vb, off, stride, (uint32_t)(uintptr_t)ib,
								   (uint32_t)kind, primType, a, b, c, (uint32_t)(uintptr_t)vs,
								   (uint32_t)(uintptr_t)ps, (uint32_t)(uintptr_t)t0,
								   (uint32_t)(uintptr_t)rt };
		for ( uint32_t p : parts )
		{
			sig ^= p;
			sig *= 16777619u;
		}
		const uint32_t occ = NextOccurrence( sig );

		Stat& st = m_stat[eye];
		++st.draws;
		if ( ff )
			++st.ff;
		if ( up )
			++st.up;
		if ( m_curScreenSized )
			++st.screenSized;

		if ( eye == 0 )
		{
			if ( m_n0 >= kMaxDraws )
			{
				++st.overflow;
				return;
			}
			if ( m_curSeg >= 0 )
			{
				++m_segs[m_curSeg].draws;
				if ( ff )
					++m_segs[m_curSeg].ff;
				if ( up )
					++m_segs[m_curSeg].up;
			}
			Rec& r = m_recs[m_n0];
			r.sig = sig;
			r.occ = occ;
			r.seg = (short)m_curSeg;
			r.screenSized = m_curScreenSized;
			CopyName( r.material, sizeof( r.material ), material );
			dev->GetVertexShaderConstantF( 0, &r.vs[0][0], kVsRegs );
			dev->GetPixelShaderConstantF( 0, &r.ps[0][0], kPsRegs );
			MapInsert( sig, occ, m_n0 );
			++m_n0;
			return;
		}

		const int idx = MapFind( sig, occ );
		if ( idx < 0 )
		{
			++st.unmatched;
			return;
		}
		Rec& r = m_recs[idx];
		float vsNow[kVsRegs][4];
		float psNow[kPsRegs][4];
		dev->GetVertexShaderConstantF( 0, &vsNow[0][0], kVsRegs );
		dev->GetPixelShaderConstantF( 0, &psNow[0][0], kPsRegs );
		Cat& cat = m_cat[r.screenSized ? 0 : 1];
		++cat.matched;
		bool any = false;
		for ( int i = 0; i < kVsRegs; ++i )
			if ( memcmp( r.vs[i], vsNow[i], 16 ) != 0 )
			{
				++cat.vs[i];
				any = true;
			}
		for ( int i = 0; i < kPsRegs; ++i )
			if ( memcmp( r.ps[i], psNow[i], 16 ) != 0 )
			{
				++cat.ps[i];
				any = true;
			}
		if ( any )
			++cat.differ;
		if ( r.seg >= 0 && r.seg < m_segCount )
		{
			++m_segs[r.seg].matched;
			if ( any )
				++m_segs[r.seg].differ;
		}
		// Two worked examples from screen-sized targets, logged with values.
		if ( any && r.screenSized && m_examples < 2 )
		{
			Example& ex = m_example[m_examples++];
			CopyName( ex.material, sizeof( ex.material ), r.material );
			ex.count = 0;
			for ( int i = 0; i < kVsRegs && ex.count < 12; ++i )
				if ( memcmp( r.vs[i], vsNow[i], 16 ) != 0 )
				{
					ex.reg[ex.count] = i;
					ex.ps[ex.count] = false;
					memcpy( ex.l[ex.count], r.vs[i], 16 );
					memcpy( ex.r[ex.count], vsNow[i], 16 );
					++ex.count;
				}
			for ( int i = 0; i < kPsRegs && ex.count < 12; ++i )
				if ( memcmp( r.ps[i], psNow[i], 16 ) != 0 )
				{
					ex.reg[ex.count] = i;
					ex.ps[ex.count] = true;
					memcpy( ex.l[ex.count], r.ps[i], 16 );
					memcpy( ex.r[ex.count], psNow[i], 16 );
					++ex.count;
				}
		}
	}

	// From the StretchRect hook, only while Recording().
	void OnCopy( IDirect3DSurface9* src, IDirect3DSurface9* dst, const char* material )
	{
		const int eye = m_state == kRecEye0 ? 0 : 1;
		++m_stat[eye].copies;
		if ( eye != 0 || m_nCopies >= kMaxCopies )
			return;
		Copy& c = m_copies[m_nCopies++];
		memset( &c, 0, sizeof( c ) );
		c.seg = m_segCount - 1;
		c.fromBackbuffer = src == m_bb;
		D3DSURFACE_DESC d;
		if ( src && SUCCEEDED( src->GetDesc( &d ) ) )
		{
			c.sw = d.Width;
			c.sh = d.Height;
			c.sms = (UINT)d.MultiSampleType;
		}
		if ( dst && SUCCEEDED( dst->GetDesc( &d ) ) )
		{
			c.dw = d.Width;
			c.dh = d.Height;
			c.dms = (UINT)d.MultiSampleType;
			c.dfmt = (UINT)d.Format;
			c.dUsage = d.Usage;
		}
		CopyName( c.material, sizeof( c.material ), material );
	}

private:
	enum : LONG
	{
		kIdle = 0,
		kArmed,
		kRecEye0,
		kBetween,
		kRecEye1
	};
	struct Rec
	{
		uint32_t sig;
		uint32_t occ;
		short seg;
		bool screenSized;
		char material[48];
		float vs[kVsRegs][4];
		float ps[kPsRegs][4];
	};
	struct Seg
	{
		void* rt;
		bool isBackbuffer;
		UINT w, h, ms, fmt;
		D3DVIEWPORT9 vp;
		unsigned int draws, ff, up, matched, differ;
		char material[48];
	};
	struct Copy
	{
		int seg;
		bool fromBackbuffer;
		UINT sw, sh, sms, dw, dh, dms, dfmt;
		DWORD dUsage;
		char material[48];
	};
	struct Stat
	{
		unsigned int draws, ff, up, screenSized, unmatched, overflow, copies;
	};
	struct Cat   // 0 = screen-sized targets, 1 = everything else
	{
		unsigned int matched, differ;
		unsigned int vs[kVsRegs];
		unsigned int ps[kPsRegs];
	};
	struct Example
	{
		char material[48];
		int count;
		int reg[12];
		bool ps[12];
		float l[12][4];
		float r[12][4];
	};
	struct MapEntry
	{
		uint32_t sig;
		uint32_t occ;
		int idx;   // -1 = empty
	};

	static void CopyName( char* out, size_t cap, const char* in )
	{
		size_t i = 0;
		if ( in )
			for ( ; i + 1 < cap && in[i]; ++i )
				out[i] = in[i];
		out[i] = 0;
	}

	bool Allocate()
	{
		if ( m_recs )
			return true;
		m_recs = static_cast<Rec*>(
			VirtualAlloc( nullptr, sizeof( Rec ) * kMaxDraws, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE ) );
		m_map = static_cast<MapEntry*>(
			VirtualAlloc( nullptr, sizeof( MapEntry ) * kMapSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE ) );
		m_occ = static_cast<MapEntry*>(
			VirtualAlloc( nullptr, sizeof( MapEntry ) * kMapSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE ) );
		if ( !m_recs || !m_map || !m_occ )
		{
			LogWarn( "sps probe: could not allocate the trace buffers" );
			m_enabled = false;
			return false;
		}
		return true;
	}

	void ResetEye( int eye )
	{
		for ( int i = 0; i < kMapSize; ++i )
			m_occ[i].idx = -1;
		if ( eye == 0 )
		{
			for ( int i = 0; i < kMapSize; ++i )
				m_map[i].idx = -1;
			memset( m_cat, 0, sizeof( m_cat ) );
		}
		m_curVp = D3DVIEWPORT9{};
	}

	// Per eye: the how-many-th time this exact draw has been seen -- the same
	// static prop mesh is drawn many times with only its model matrix changed.
	uint32_t NextOccurrence( uint32_t sig )
	{
		uint32_t h = sig * 2654435761u;
		for ( int probe = 0; probe < kMapSize; ++probe )
		{
			MapEntry& e = m_occ[( h + probe ) & ( kMapSize - 1 )];
			if ( e.idx < 0 )
			{
				e.sig = sig;
				e.idx = 1;
				return 0;
			}
			if ( e.sig == sig )
				return (uint32_t)e.idx++;
		}
		return 0xFFFFFFFF;
	}

	void MapInsert( uint32_t sig, uint32_t occ, int idx )
	{
		uint32_t h = ( sig ^ ( occ * 0x9E3779B1u ) ) * 2654435761u;
		for ( int probe = 0; probe < kMapSize; ++probe )
		{
			MapEntry& e = m_map[( h + probe ) & ( kMapSize - 1 )];
			if ( e.idx < 0 )
			{
				e.sig = sig;
				e.occ = occ;
				e.idx = idx;
				return;
			}
		}
	}

	int MapFind( uint32_t sig, uint32_t occ ) const
	{
		uint32_t h = ( sig ^ ( occ * 0x9E3779B1u ) ) * 2654435761u;
		for ( int probe = 0; probe < kMapSize; ++probe )
		{
			const MapEntry& e = m_map[( h + probe ) & ( kMapSize - 1 )];
			if ( e.idx < 0 )
				return -1;
			if ( e.sig == sig && e.occ == occ )
				return e.idx;
		}
		return -1;
	}

	static int AppendRegs( char* line, size_t cap, int len, const unsigned int* diff, int n,
						   unsigned int matched, char prefix )
	{
		bool anyReg = false;
		for ( int i = 0; i < n; ++i )
		{
			if ( !diff[i] )
				continue;
			anyReg = true;
			len += _snprintf_s( line + len, cap - len, _TRUNCATE, " %c%d %.0f%%", prefix, i,
								100.0 * diff[i] / ( matched ? matched : 1 ) );
		}
		if ( !anyReg )
			len += _snprintf_s( line + len, cap - len, _TRUNCATE, " none" );
		return len;
	}

	void Analyze()
	{
		const Stat& s0 = m_stat[0];
		const Stat& s1 = m_stat[1];
		const unsigned int matched = m_cat[0].matched + m_cat[1].matched;
		Log( "sps probe #%d: eye 0 %u draws (%u fixed-function, %u UP, %u to screen-sized targets, "
			 "%u past the buffer), eye 1 %u | %u matched (%.0f%% of eye 1), %u unmatched | screen "
			 "copies: eye 0 %u, eye 1 %u | backbuffer %ux%u",
			 m_done + 1, s0.draws, s0.ff, s0.up, s0.screenSized, s0.overflow, s1.draws, matched,
			 100.0 * matched / ( s1.draws ? s1.draws : 1 ), s1.unmatched, s0.copies, s1.copies,
			 m_bbW, m_bbH );
		for ( int k = 0; k < 2; ++k )
		{
			const Cat& c = m_cat[k];
			char line[1400];
			int len = _snprintf_s( line, sizeof( line ), _TRUNCATE,
								   "sps probe: %s: %u matched draws, %u differ between eyes. Per-eye "
								   "VS registers:",
								   k == 0 ? "screen-sized targets" : "other targets", c.matched, c.differ );
			len = AppendRegs( line, sizeof( line ), len, c.vs, kVsRegs, c.matched, 'c' );
			len += _snprintf_s( line + len, sizeof( line ) - len, _TRUNCATE, " | PS:" );
			AppendRegs( line, sizeof( line ), len, c.ps, kPsRegs, c.matched, 'c' );
			Log( "%s", line );
		}
		for ( int e = 0; e < m_examples; ++e )
		{
			const Example& ex = m_example[e];
			Log( "sps probe: example %d, \"%s\":", e + 1, ex.material );
			for ( int i = 0; i < ex.count; ++i )
				Log( "sps probe:   %s c%-3d L (%.4g %.4g %.4g %.4g)  R (%.4g %.4g %.4g %.4g)",
					 ex.ps[i] ? "PS" : "VS", ex.reg[i], ex.l[i][0], ex.l[i][1], ex.l[i][2], ex.l[i][3],
					 ex.r[i][0], ex.r[i][1], ex.r[i][2], ex.r[i][3] );
		}
		Log( "sps probe: eye 0 frame structure, %d segment(s), %d screen copy(ies) -- 'same' = matched "
			 "draws whose constants were identical in both eyes:",
			 m_segCount, m_nCopies );
		int copy = 0;
		for ( int i = 0; i < m_segCount; ++i )
		{
			const Seg& g = m_segs[i];
			Log( "sps probe:  [%2d] RT %ux%u ms%u fmt%u%s vp %lu,%lu %lux%lu z%.2f-%.2f | %u draws (ff %u, "
				 "up %u) same %u/%u | \"%s\"",
				 i + 1, g.w, g.h, g.ms, g.fmt, g.isBackbuffer ? " BACKBUFFER" : "", g.vp.X, g.vp.Y,
				 g.vp.Width, g.vp.Height, g.vp.MinZ, g.vp.MaxZ, g.draws, g.ff, g.up,
				 g.matched - g.differ, g.matched, g.material );
			for ( ; copy < m_nCopies && m_copies[copy].seg <= i; ++copy )
			{
				const Copy& c = m_copies[copy];
				Log( "sps probe:        copy: %ux%u ms%u%s -> %ux%u ms%u fmt%u usage 0x%lX (\"%s\")", c.sw,
					 c.sh, c.sms, c.fromBackbuffer ? " (backbuffer)" : "", c.dw, c.dh, c.dms, c.dfmt,
					 c.dUsage, c.material );
			}
		}
	}

	volatile bool m_enabled = false;
	volatile LONG m_state = kIdle;
	DWORD m_lastArm = 0;
	int m_done = 0;

	Rec* m_recs = nullptr;
	MapEntry* m_map = nullptr;
	MapEntry* m_occ = nullptr;
	int m_n0 = 0;
	Seg m_segs[kMaxSegs] = {};
	int m_segCount = 0;
	int m_curSeg = -1;
	Copy m_copies[kMaxCopies] = {};
	int m_nCopies = 0;
	Stat m_stat[2] = {};
	Cat m_cat[2] = {};
	Example m_example[2] = {};
	int m_examples = 0;

	void* m_bb = nullptr;
	UINT m_bbW = 0, m_bbH = 0;
	void* m_curRt = nullptr;
	D3DVIEWPORT9 m_curVp = {};
	bool m_curScreenSized = false;
};

inline StereoTrace g_spsTrace;

// StretchRect (IDirect3DDevice9 slot 34): only counted, while a trace records.
using SpsStretchRectFn = HRESULT( __stdcall* )( IDirect3DDevice9*, IDirect3DSurface9*, const RECT*,
												IDirect3DSurface9*, const RECT*, D3DTEXTUREFILTERTYPE );
inline VTableHook g_spsStretchHook;
inline SpsStretchRectFn g_spsOriginalStretchRect = nullptr;
inline const char* ( *g_spsMaterialName )() = nullptr;

inline HRESULT __stdcall Detour_SpsStretchRect( IDirect3DDevice9* device, IDirect3DSurface9* src,
												const RECT* srcRect, IDirect3DSurface9* dst,
												const RECT* dstRect, D3DTEXTUREFILTERTYPE filter )
{
	if ( g_spsTrace.Recording() )
		g_spsTrace.OnCopy( src, dst, g_spsMaterialName ? g_spsMaterialName() : "" );
	return g_spsOriginalStretchRect( device, src, srcRect, dst, dstRect, filter );
}

inline void InstallSpsHooks( IDirect3DDevice9* device )
{
	g_spsOriginalStretchRect = reinterpret_cast<SpsStretchRectFn>(
		g_spsStretchHook.Install( device, 34, (void*)&Detour_SpsStretchRect ) );
	if ( !g_spsOriginalStretchRect )
		LogWarn( "sps probe: could not hook StretchRect -- screen copies will not be counted" );
}

} // namespace sinvr
