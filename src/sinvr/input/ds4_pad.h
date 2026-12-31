// A PlayStation 4 controller, read directly: buttons, sticks, rumble and gyro.
//
// XInput has no gyro, and a PS4 pad is not an XInput device at all unless Steam
// Input pretends it is one. So the pad's own HID reports are read on a worker
// thread, by cable or Bluetooth, shared with whatever else has it open.
//
// The layouts are those of the Linux kernel's hid-playstation driver. Over
// Bluetooth the pad sends a short report without the gyro until it is asked for
// its calibration; asking is what switches it to the long one.
//
// The pad's axes: x to its right, y up out of its face, z towards the player;
// turns are right-handed, so +x lifts the front and +y turns it to the left.
#pragma once

#include <windows.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <math.h>
#include <string.h>
#include <initializer_list>

#include "../../common/log.h"

#pragma comment( lib, "hid.lib" )
#pragma comment( lib, "setupapi.lib" )

namespace sinvr {

struct Ds4State
{
	bool valid = false;
	float lx = 0, ly = 0, rx = 0, ry = 0;   // -1..1, up is +
	unsigned int buttons = 0;               // kDs4... bits
	bool motion = false;                    // the two below are there
	short gyro[3] = {}, accel[3] = {};
	unsigned short stamp = 0;               // 16/3 microseconds each
};

enum Ds4Button : unsigned int
{
	kDs4Up = 1, kDs4Down = 2, kDs4Left = 4, kDs4Right = 8,
	kDs4Square = 0x10, kDs4Cross = 0x20, kDs4Circle = 0x40, kDs4Triangle = 0x80,
	kDs4L1 = 0x100, kDs4R1 = 0x200, kDs4L2 = 0x400, kDs4R2 = 0x800,
	kDs4Share = 0x1000, kDs4Options = 0x2000, kDs4L3 = 0x4000, kDs4R3 = 0x8000,
	kDs4Touch = 0x20000,
};

// One input report. Pure, so it can be tested without a pad.
inline bool ParseDs4( const BYTE* r, unsigned int n, bool bluetooth, Ds4State& s )
{
	const BYTE* b = nullptr;
	bool motion = false;
	if ( n >= 10 && r[0] == 0x01 )
	{
		b = r + 1;
		motion = !bluetooth && n >= 64;
	}
	else if ( n >= 78 && r[0] == 0x11 && bluetooth )
	{
		b = r + 3;
		motion = true;
	}
	if ( !b )
		return false;
	const auto Axis = []( BYTE v ) { return ( (float)v - 127.5f ) / 127.5f; };
	s.valid = true;
	s.lx = Axis( b[0] );
	s.ly = -Axis( b[1] );
	s.rx = Axis( b[2] );
	s.ry = -Axis( b[3] );
	static const BYTE dpad[8] = { 1, 1 | 8, 8, 2 | 8, 2, 2 | 4, 4, 1 | 4 };   // from up, clockwise
	unsigned int bits = ( b[4] & 0x0F ) < 8 ? dpad[b[4] & 0x0F] : 0u;
	bits |= b[4] & 0xF0u;                        // square cross circle triangle
	bits |= (unsigned int)b[5] << 8;             // L1 R1 L2 R2 share options L3 R3
	bits |= ( b[6] & 0x02u ) ? kDs4Touch : 0u;
	bits &= ~( kDs4L2 | kDs4R2 );                // by how far, as XInput's are
	bits |= ( b[7] > 60 ? kDs4L2 : 0u ) | ( b[8] > 60 ? kDs4R2 : 0u );
	s.buttons = bits;
	s.motion = motion;
	if ( motion )
	{
		memcpy( &s.stamp, b + 9, 2 );
		memcpy( s.gyro, b + 12, 6 );
		memcpy( s.accel, b + 18, 6 );
	}
	return true;
}

// Raw gyro to degrees a second: the pad's own calibration, or the nominal scale
// where that is missing or makes no sense.
struct Ds4Calibration
{
	float bias[3] = { 0, 0, 0 };
	float scale[3] = { kNominal, kNominal, kNominal };
	bool fromPad = false;
	static constexpr float kNominal = 1.0f / 16.4f;

	// The feature report: 0x02 by cable, 0x05 over Bluetooth.
	bool Read( const BYTE* r, bool bluetooth )
	{
		short v[11];
		memcpy( v, r + 1, sizeof( v ) );
		// bias x y z; then the readings at a known speed, each way.
		const int plus[3] = { 3, bluetooth ? 4 : 5, bluetooth ? 5 : 7 };
		const int minus[3] = { bluetooth ? 6 : 4, bluetooth ? 7 : 6, 8 };
		const float speed2 = (float)v[9] + (float)v[10];
		float s[3];
		for ( int k = 0; k < 3; ++k )
		{
			const float range = fabsf( (float)v[plus[k]] - v[k] ) + fabsf( (float)v[minus[k]] - v[k] );
			s[k] = range > 1.0f ? speed2 / range : 0.0f;
			if ( !( s[k] > kNominal * 0.7f && s[k] < kNominal * 1.4f ) || abs( v[k] ) > 400 )
				return false;
		}
		for ( int k = 0; k < 3; ++k )
		{
			scale[k] = s[k];
			bias[k] = v[k];
		}
		return fromPad = true;
	}
};

// How far the pad has been turned, from its gyro: left and up, in degrees, as the
// player sees them however the pad is tilted. Pure, so it can be tested.
class GyroTurn
{
public:
	void Reset() { *this = GyroTurn(); }

	// w: degrees a second. a: the accelerometer, any scale.
	void Step( const float w0[3], const float a[3], float dt )
	{
		if ( !( dt > 0.0f ) || dt > 0.1f )
			return;
		// Lying or held still for a while: what the gyro still reads is its drift.
		for ( int k = 0; k < 3; ++k )
		{
			if ( m_stillFor == 0.0f )
				m_lo[k] = m_hi[k] = w0[k], m_sum[k] = 0.0f;
			m_lo[k] = w0[k] < m_lo[k] ? w0[k] : m_lo[k];
			m_hi[k] = w0[k] > m_hi[k] ? w0[k] : m_hi[k];
			m_sum[k] += w0[k] * dt;
		}
		m_stillFor += dt;
		bool still = true;
		for ( int k = 0; k < 3; ++k )
			still = still && m_hi[k] - m_lo[k] < 1.2f && fabsf( m_sum[k] / m_stillFor ) < 6.0f;
		if ( !still )
			m_stillFor = 0.0f;
		else if ( m_stillFor > 1.5f )
		{
			for ( int k = 0; k < 3; ++k )
				m_drift[k] = m_sum[k] / m_stillFor;
			m_stillFor = 0.0f;
			++m_calibrated;
		}
		float w[3];
		for ( int k = 0; k < 3; ++k )
			w[k] = w0[k] - m_drift[k];

		// Which way is up, in the pad's frame: turned by the gyro, pulled slowly to
		// the accelerometer.
		const float r = 0.01745329252f * dt;
		float g[3] = { m_up[0] - ( w[1] * m_up[2] - w[2] * m_up[1] ) * r,
					   m_up[1] - ( w[2] * m_up[0] - w[0] * m_up[2] ) * r,
					   m_up[2] - ( w[0] * m_up[1] - w[1] * m_up[0] ) * r };
		const float al = sqrtf( a[0] * a[0] + a[1] * a[1] + a[2] * a[2] );
		const float k = m_haveUp ? ( dt < 0.5f ? dt / 0.5f : 1.0f ) : 1.0f;
		if ( al > 1.0f )
		{
			for ( int i = 0; i < 3; ++i )
				g[i] += ( a[i] / al - g[i] ) * k;
			m_haveUp = true;
		}
		const float gl = sqrtf( g[0] * g[0] + g[1] * g[1] + g[2] * g[2] );
		if ( gl > 0.01f )
			for ( int i = 0; i < 3; ++i )
				m_up[i] = g[i] / gl;

		// Left is a turn about up; the nose lifting is a turn about the pad's right.
		m_left += Steady( w[0] * m_up[0] + w[1] * m_up[1] + w[2] * m_up[2] ) * dt;
		m_lift += Steady( w[0] ) * dt;
	}
	void Take( float& left, float& lift )
	{
		left = m_left;
		lift = m_lift;
		m_left = m_lift = 0.0f;
	}
	int Calibrated() const { return m_calibrated; }
	const float* Drift() const { return m_drift; }

private:
	// A hand's tremble, under about a degree a second, fades out.
	static float Steady( float v )
	{
		const float a = fabsf( v );
		return a < 1.0f ? v * a : v;
	}
	float m_up[3] = { 0, 1, 0 };
	bool m_haveUp = false;
	float m_drift[3] = {}, m_lo[3] = {}, m_hi[3] = {}, m_sum[3] = {};
	float m_stillFor = 0.0f;
	float m_left = 0.0f, m_lift = 0.0f;
	int m_calibrated = 0;
};

// The rumble report. Returns its length.
inline int BuildDs4Rumble( BYTE out[78], bool bluetooth, BYTE heavy, BYTE light )
{
	memset( out, 0, 78 );
	BYTE* c = out + ( bluetooth ? 3 : 1 );
	out[0] = bluetooth ? 0x11 : 0x05;
	if ( bluetooth )
		out[1] = 0xC4;   // HID, with a checksum; a report every 4 ms
	c[0] = 0x01;         // the motors only: the light stays as it is
	c[3] = light;
	c[4] = heavy;
	if ( !bluetooth )
		return 32;
	// CRC-32 over the Bluetooth header byte and the report.
	DWORD crc = 0xFFFFFFFFu;
	for ( int i = -1; i < 74; ++i )
	{
		crc ^= i < 0 ? 0xA2u : out[i];
		for ( int k = 0; k < 8; ++k )
			crc = ( crc >> 1 ) ^ ( ( crc & 1 ) ? 0xEDB88320u : 0u );
	}
	crc = ~crc;
	memcpy( out + 74, &crc, 4 );
	return 78;
}

class Ds4Pad
{
public:
	void Start()
	{
		if ( !m_thread )
			m_thread = CreateThread( nullptr, 0, &Thread, this, 0, nullptr );
	}
	// What it is doing now; `tapped` gathers presses since the last call, and the
	// turn is what the gyro measured since then.
	Ds4State Read( unsigned int& tapped, float& left, float& lift )
	{
		AcquireSRWLockExclusive( &m_lock );
		const Ds4State s = m_state;
		tapped = m_tapped;
		m_tapped = 0;
		m_turn.Take( left, lift );
		ReleaseSRWLockExclusive( &m_lock );
		return s;
	}
	void Rumble( WORD heavy, WORD light ) { m_wantRumble = ( heavy & 0xFF00 ) | ( light >> 8 ); }
	bool Connected() const { return m_connected; }

	void LogState() const
	{
		if ( !m_connected )
		{
			Log( "PS4 pad: none connected%s", m_denied ? " (one is there, but another program holds it)" : "" );
			return;
		}
		const float* d = m_turn.Drift();
		Log( "PS4 pad: %s | %u reports, gyro %s, calibration %s | drift %.1f %.1f %.1f deg/s, "
			 "measured %d time(s)", m_bluetooth ? "Bluetooth" : "cable", m_reports,
			 m_state.motion ? "on" : "NOT IN THE REPORTS", m_cal.fromPad ? "the pad's own" : "nominal",
			 d[0], d[1], d[2], m_turn.Calibrated() );
	}

private:
	static DWORD WINAPI Thread( LPVOID self )
	{
		Ds4Pad* const p = static_cast<Ds4Pad*>( self );
		p->m_event = CreateEventA( nullptr, TRUE, FALSE, nullptr );
		p->m_writeEvent = CreateEventA( nullptr, TRUE, FALSE, nullptr );
		for ( ;; )
		{
			if ( p->Open() )
				p->Run();
			Sleep( 2500 );
		}
	}

	bool Open()
	{
		GUID guid;
		HidD_GetHidGuid( &guid );
		const HDEVINFO set = SetupDiGetClassDevsA( &guid, nullptr, nullptr,
												   DIGCF_PRESENT | DIGCF_DEVICEINTERFACE );
		if ( set == INVALID_HANDLE_VALUE )
			return false;
		bool denied = false;
		SP_DEVICE_INTERFACE_DATA di = { sizeof( di ) };
		for ( DWORD i = 0; m_file == INVALID_HANDLE_VALUE &&
						   SetupDiEnumDeviceInterfaces( set, nullptr, &guid, i, &di ); ++i )
		{
			alignas( 8 ) char buf[1024];
			auto* const d = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_A*>( buf );
			d->cbSize = sizeof( *d );
			if ( !SetupDiGetDeviceInterfaceDetailA( set, &di, d, sizeof( buf ), nullptr, nullptr ) )
				continue;
			_strlwr_s( d->DevicePath, sizeof( buf ) - offsetof( SP_DEVICE_INTERFACE_DETAIL_DATA_A, DevicePath ) );
			// Sony's; by cable "vid_054c&pid_09cc", by Bluetooth "vid&0002054c_pid&09cc".
			if ( !strstr( d->DevicePath, "054c" ) )
				continue;
			const bool bt = strstr( d->DevicePath, "{00001124" ) != nullptr;
			if ( !strstr( d->DevicePath, bt ? "pid&05c4" : "pid_05c4" ) &&
				 !strstr( d->DevicePath, bt ? "pid&09cc" : "pid_09cc" ) &&
				 !strstr( d->DevicePath, "pid_0ba0" ) )
				continue;
			for ( const DWORD access : { GENERIC_READ | GENERIC_WRITE, GENERIC_READ + 0ul } )
			{
				m_file = CreateFileA( d->DevicePath, access, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
									  OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr );
				m_canWrite = ( access & GENERIC_WRITE ) != 0;
				if ( m_file != INVALID_HANDLE_VALUE )
					break;
				denied = true;
			}
			if ( m_file == INVALID_HANDLE_VALUE )
				continue;
			m_bluetooth = bt;
			// The gamepad itself, not one of the pad's other faces.
			HIDP_CAPS caps = {};
			PHIDP_PREPARSED_DATA pp = nullptr;
			if ( HidD_GetPreparsedData( m_file, &pp ) )
			{
				HidP_GetCaps( pp, &caps );
				HidD_FreePreparsedData( pp );
			}
			m_inLen = caps.InputReportByteLength;
			m_featureLen = caps.FeatureReportByteLength;
			if ( caps.UsagePage != 1 || caps.Usage != 5 || m_inLen < 10 || m_inLen > sizeof( m_in ) )
			{
				CloseHandle( m_file );
				m_file = INVALID_HANDLE_VALUE;
			}
		}
		SetupDiDestroyDeviceInfoList( set );
		if ( denied && m_file == INVALID_HANDLE_VALUE && !m_denied )
			LogWarn( "PS4 pad: found, but another program will not share it (DS4Windows? HidHide?)" );
		m_denied = denied && m_file == INVALID_HANDLE_VALUE;
		if ( m_file == INVALID_HANDLE_VALUE )
			return false;
		HidD_SetNumInputBuffers( m_file, 16 );
		AskCalibration();
		return true;
	}

	void AskCalibration()
	{
		BYTE f[1024] = {};
		f[0] = m_bluetooth ? 0x05 : 0x02;
		const ULONG n = m_featureLen > 64 && m_featureLen <= sizeof( f ) ? m_featureLen : 64;
		const bool got = HidD_GetFeature( m_file, f, n ) != FALSE;
		m_cal = Ds4Calibration();
		if ( got )
			m_cal.Read( f, m_bluetooth );
	}

	void Run()
	{
		m_connected = true;
		m_reports = 0;
		m_sentRumble = 0;
		AcquireSRWLockExclusive( &m_lock );
		m_turn.Reset();
		ReleaseSRWLockExclusive( &m_lock );
		Log( "PS4 pad: connected by %s%s, gyro calibration %s", m_bluetooth ? "Bluetooth" : "cable",
			 m_canWrite ? "" : " (read only: no vibration)", m_cal.fromPad ? "from the pad" : "nominal" );
		bool pending = false, asked = false;
		OVERLAPPED ov = {};
		int quiet = 0;
		for ( ;; )
		{
			DWORD got = 0;
			if ( !pending )
			{
				ov = OVERLAPPED();
				ov.hEvent = m_event;
				ResetEvent( m_event );
				if ( !ReadFile( m_file, m_in, m_inLen, nullptr, &ov ) && GetLastError() != ERROR_IO_PENDING )
					break;
				pending = true;
			}
			if ( WaitForSingleObject( m_event, 20 ) == WAIT_OBJECT_0 )
			{
				pending = false;
				if ( !GetOverlappedResult( m_file, &ov, &got, FALSE ) )
					break;
				quiet = 0;
				Report( got );
				// Still the short report: ask again, once.
				if ( m_bluetooth && !asked && m_reports == 250 && !m_state.motion )
				{
					asked = true;
					AskCalibration();
				}
			}
			else if ( ++quiet == 150 )   // three seconds: let go of whatever was held
			{
				AcquireSRWLockExclusive( &m_lock );
				m_state = Ds4State();
				ReleaseSRWLockExclusive( &m_lock );
			}
			SendRumble();
		}
		if ( pending )
		{
			DWORD got = 0;
			CancelIo( m_file );
			GetOverlappedResult( m_file, &ov, &got, TRUE );
		}
		CloseHandle( m_file );
		m_file = INVALID_HANDLE_VALUE;
		m_connected = false;
		AcquireSRWLockExclusive( &m_lock );
		m_state = Ds4State();
		m_tapped = 0;
		ReleaseSRWLockExclusive( &m_lock );
		Log( "PS4 pad: disconnected" );
	}

	void Report( DWORD n )
	{
		Ds4State s;
		if ( !ParseDs4( m_in, n, m_bluetooth, s ) )
			return;
		++m_reports;
		AcquireSRWLockExclusive( &m_lock );
		m_tapped |= s.buttons & ~m_state.buttons;
		if ( s.motion && m_state.motion )
		{
			const float dt = (unsigned short)( s.stamp - m_state.stamp ) * ( 16.0f / 3.0f ) * 1e-6f;
			float w[3], a[3];
			for ( int k = 0; k < 3; ++k )
			{
				w[k] = ( s.gyro[k] - m_cal.bias[k] ) * m_cal.scale[k];
				a[k] = s.accel[k];
			}
			m_turn.Step( w, a, dt );
		}
		m_state = s;
		ReleaseSRWLockExclusive( &m_lock );
	}

	void SendRumble()
	{
		const LONG want = m_wantRumble;
		const DWORD now = GetTickCount();
		if ( !m_canWrite || want == m_sentRumble || now - m_rumbleMs < 15 )
			return;
		m_rumbleMs = now;
		m_sentRumble = want;
		BYTE out[78];
		const int n = BuildDs4Rumble( out, m_bluetooth, (BYTE)( want >> 8 ), (BYTE)want );
		OVERLAPPED ov = {};
		ov.hEvent = m_writeEvent;
		ResetEvent( m_writeEvent );
		DWORD wrote = 0;
		if ( WriteFile( m_file, out, n, nullptr, &ov ) || GetLastError() == ERROR_IO_PENDING )
		{
			if ( WaitForSingleObject( m_writeEvent, 50 ) != WAIT_OBJECT_0 )
				CancelIoEx( m_file, &ov );
			GetOverlappedResult( m_file, &ov, &wrote, TRUE );
		}
	}

	HANDLE m_thread = nullptr, m_event = nullptr, m_writeEvent = nullptr;
	HANDLE m_file = INVALID_HANDLE_VALUE;
	bool m_canWrite = false, m_bluetooth = false, m_denied = false;
	volatile bool m_connected = false;
	DWORD m_inLen = 0, m_featureLen = 0, m_rumbleMs = 0;
	BYTE m_in[1024] = {};
	unsigned int m_reports = 0;
	Ds4Calibration m_cal;
	volatile LONG m_wantRumble = 0;
	LONG m_sentRumble = 0;

	SRWLOCK m_lock = SRWLOCK_INIT;   // the rest
	Ds4State m_state;
	unsigned int m_tapped = 0;
	GyroTurn m_turn;
};

} // namespace sinvr
