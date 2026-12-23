// Makes SE1/models/sinvr/blade_vr.* from the player's own blade.* at launch.
//
// A port of tools/hand_pose/blade_reweight.py -- the reasoning, the measured
// blend widths and the file layouts are documented there. KEEP THE TWO IN STEP:
// the outputs are byte-identical, and that is how this was checked. The result
// is derived from the game's own model, so it is never shipped, only made here.
//
// Every finger vertex in blade.mdl follows exactly one bone, so a bent finger
// tears the glove; this blends the joints. Only weights change. The originals
// are read, never written. All offsets come from files, so all are checked.
#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>
#include <array>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace bladevr {

enum class Result { Made, UpToDate, NoSource, Failed };

class Bytes
{
public:
	std::vector<char> d;
	bool bad = false;

	bool Load( const std::filesystem::path& p )
	{
		std::ifstream f( p, std::ios::binary );
		if ( !f )
			return false;
		d.assign( std::istreambuf_iterator<char>( f ), std::istreambuf_iterator<char>() );
		return !d.empty();
	}
	template <typename T> T Get( int64_t at )
	{
		T v{};
		if ( at < 0 || at + (int64_t)sizeof( T ) > (int64_t)d.size() )
			bad = true;
		else
			memcpy( &v, d.data() + at, sizeof( T ) );
		return v;
	}
	template <typename T> void Put( int64_t at, T v )
	{
		if ( at < 0 || at + (int64_t)sizeof( T ) > (int64_t)d.size() )
			bad = true;
		else
			memcpy( d.data() + at, &v, sizeof( T ) );
	}
	int32_t I( int64_t at ) { return Get<int32_t>( at ); }
	std::string Str( int64_t at )
	{
		std::string s;
		for ( char c; s.size() < 256 && ( c = Get<char>( at + (int64_t)s.size() ) ) != 0; )
			s.push_back( c );
		return s;
	}
};

using V3 = std::array<double, 3>;
inline V3 Sub( const V3& a, const V3& b ) { return { a[0] - b[0], a[1] - b[1], a[2] - b[2] }; }
inline double Dot( const V3& a, const V3& b ) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline double Norm( const V3& a ) { return sqrt( Dot( a, a ) ); }

struct Use { int64_t at; std::map<int, int> slots; };          // a .vtx vertex, bone -> slot
struct Change { int child, parent; double weight; };

constexpr int kVvdVertex = 48;
constexpr int kMaxCount = 100000;   // far above anything in a real model

inline bool SaneCount( int n ) { return n >= 0 && n <= kMaxCount; }

// Which .vtx vertices use each .vvd vertex.
inline bool ReadUses( Bytes& mdl, Bytes& x, std::map<int, std::vector<Use>>& uses )
{
	const int nbpX = x.I( 28 ), bpOff = x.I( 32 ), nbp = mdl.I( 0xE8 ), bpi = mdl.I( 0xEC );
	for ( int p = 0; p < min( nbp, nbpX ); ++p )
	{
		const int64_t mbp = (int64_t)bpi + p * 16;
		const int nmodels = mdl.I( mbp + 4 ), modelindex = mdl.I( mbp + 12 );
		const int64_t xbp = (int64_t)bpOff + p * 8;
		const int xnm = x.I( xbp ), xmo = x.I( xbp + 4 );
		for ( int mi = 0; mi < min( nmodels, xnm ); ++mi )
		{
			const int64_t m = mbp + modelindex + (int64_t)mi * 148;
			const int nmesh = mdl.I( m + 72 ), meshindex = mdl.I( m + 76 );
			const int vertexindex = mdl.I( m + 84 );
			const int64_t xm = xbp + xmo + (int64_t)mi * 8;
			const int nlod = x.I( xm ), lodoff = x.I( xm + 4 );
			for ( int lod = 0; lod < nlod; ++lod )
			{
				const int64_t xl = xm + lodoff + (int64_t)lod * 12;
				const int xnmesh = x.I( xl ), xmeshoff = x.I( xl + 4 );
				for ( int k = 0; k < min( nmesh, xnmesh ); ++k )
				{
					if ( x.bad || mdl.bad )
						return false;
					const int vertoffset = mdl.I( m + meshindex + (int64_t)k * 116 + 12 );
					const int64_t xmesh = xl + xmeshoff + (int64_t)k * 9;
					const int nsg = x.I( xmesh ), sgoff = x.I( xmesh + 4 );
					for ( int g = 0; g < nsg; ++g )
					{
						const int64_t sg = xmesh + sgoff + (int64_t)g * 25;
						const int nv = x.I( sg ), voff = x.I( sg + 4 );
						const int nstrip = x.I( sg + 16 ), soff = x.I( sg + 20 );
						if ( !SaneCount( nv ) || !SaneCount( nstrip ) || x.bad || mdl.bad )
							return false;
						std::map<int, int> hw;
						if ( nstrip == 1 )   // several strips have several palettes: leave alone
						{
							const int64_t st = sg + soff;
							const int nbsc = x.I( st + 19 ), bsco = x.I( st + 23 );
							for ( int q = 0; q < nbsc && !x.bad; ++q )
								hw.emplace( x.I( st + bsco + (int64_t)q * 8 + 4 ),
											x.I( st + bsco + (int64_t)q * 8 ) );
						}
						for ( int vi = 0; vi < nv; ++vi )
						{
							const int64_t vo = sg + voff + (int64_t)vi * 9;
							uses[vertexindex / kVvdVertex + vertoffset +
								 x.Get<uint16_t>( vo + 4 )].push_back( { vo, hw } );
						}
					}
				}
				if ( x.bad || mdl.bad )
					return false;
			}
			if ( x.bad || mdl.bad )
				return false;
		}
	}
	return !x.bad && !mdl.bad;
}

// Reweights the three files in place. `why` says what was wrong on failure.
inline bool Reweight( Bytes& mdl, Bytes& vvd, Bytes& vtx, int& changed, std::string& why )
{
	changed = 0;
	if ( mdl.I( 0 ) != 0x54534449 || mdl.I( 4 ) != 44 || vvd.I( 0 ) != 0x56534449 ||
		 vtx.I( 0 ) != 7 )
	{
		why = "unexpected model format";
		return false;
	}
	if ( vvd.I( 48 ) != 0 )
	{
		why = "blade.vvd has vertex fixups";
		return false;
	}

	// ---- bones ----
	const int nb = mdl.I( 0x9C ), bi = mdl.I( 0xA0 );
	if ( nb <= 0 || nb > 128 )
	{
		why = "unexpected bone count";
		return false;
	}
	std::vector<std::string> names( nb );
	std::vector<int> parents( nb );
	std::vector<V3> pos( nb );
	for ( int i = 0; i < nb; ++i )
	{
		const int64_t o = (int64_t)bi + i * 216;
		names[i] = mdl.Str( o + mdl.I( o ) );
		parents[i] = mdl.I( o + 4 );
		double m[3][4];
		for ( int r = 0; r < 3; ++r )
			for ( int c = 0; c < 4; ++c )
				m[r][c] = mdl.Get<float>( o + 96 + 16 * r + 4 * c );
		for ( int c = 0; c < 3; ++c )
			pos[i][c] = -( m[0][c] * m[0][3] + m[1][c] * m[1][3] + m[2][c] * m[2][3] );
	}
	auto idx = [&]( const std::string& n ) {
		for ( int i = 0; i < nb; ++i )
			if ( names[i] == n )
				return i;
		return -1;
	};

	std::map<int, std::vector<Use>> uses;
	if ( mdl.bad || !ReadUses( mdl, vtx, uses ) )
	{
		why = "the model files do not parse";
		return false;
	}

	// ---- plan ----
	static const double kZones[3][2] = { { -0.06, 0.22 }, { -0.06, 0.08 }, { -0.08, 0.08 } };
	const int nverts = vvd.I( 16 ), vstart = vvd.I( 56 );
	if ( !SaneCount( nverts ) )
	{
		why = "unexpected vertex count";
		return false;
	}
	std::map<int, Change> changes;
	for ( const char* side : { "R", "L" } )
	{
		const std::string pre = std::string( "ValveBiped.Bip01_" ) + side + "_";
		const int hand = idx( pre + "Hand" ), mid = idx( pre + "Finger2" );
		if ( hand < 0 || mid < 0 )
			continue;
		const double handLen = Norm( Sub( pos[mid], pos[hand] ) );
		struct Joint { int k, par, c; V3 j, axis; };
		std::vector<Joint> joints;
		for ( int f = 0; f < 5; ++f )
		{
			const std::string fn = pre + "Finger" + std::to_string( f );
			const int chain[3] = { idx( fn ), idx( fn + "1" ), idx( fn + "2" ) };
			if ( chain[0] < 0 || chain[1] < 0 || chain[2] < 0 )
				continue;
			for ( int k = 0; k < 3; ++k )
			{
				if ( f == 0 && k == 0 )
					continue;   // Blade's thumb base already blends
				const int c = chain[k];
				V3 a = Sub( pos[k < 2 ? chain[k + 1] : c], pos[k < 2 ? c : chain[k - 1]] );
				const double n = Norm( a );
				if ( !( n > 0.0 ) || parents[c] < 0 || parents[c] >= nb )
					continue;
				joints.push_back( { k, parents[c], c, pos[c], { a[0] / n, a[1] / n, a[2] / n } } );
			}
		}
		for ( int vi = 0; vi < nverts; ++vi )
		{
			const int64_t o = (int64_t)vstart + (int64_t)vi * kVvdVertex;
			if ( vvd.Get<uint8_t>( o + 15 ) != 1 || vvd.Get<float>( o ) < 0.999 )
				continue;
			const int bone = vvd.Get<int8_t>( o + 12 );
			const V3 p = { vvd.Get<float>( o + 16 ), vvd.Get<float>( o + 20 ),
						   vvd.Get<float>( o + 24 ) };
			bool have = false;
			double best = 0, bt = 0, b0 = 0, b1 = 0;
			int bpar = 0, bc = 0;
			for ( const Joint& j : joints )
			{
				if ( bone != j.par && bone != j.c )
					continue;
				const V3 rel = Sub( p, j.j );
				const double t = Dot( rel, j.axis ) / handLen;
				if ( !( kZones[j.k][0] < t && t < kZones[j.k][1] ) )
					continue;
				const V3 along = { j.axis[0] * t * handLen, j.axis[1] * t * handLen,
								   j.axis[2] * t * handLen };
				const double lat = Norm( Sub( rel, along ) ) / handLen;
				if ( j.par == hand && lat > 0.3 )
					continue;
				const double score = j.par == hand ? lat : fabs( t );
				if ( !have || score < best )
				{
					have = true;
					best = score; bt = t; b0 = kZones[j.k][0]; b1 = kZones[j.k][1];
					bpar = j.par; bc = j.c;
				}
			}
			if ( !have )
				continue;
			double s = ( bt - b0 ) / ( b1 - b0 );
			s = s < 0.0 ? 0.0 : s > 1.0 ? 1.0 : s;
			s = s * s * ( 3 - 2 * s );
			if ( s >= 0.02 && s <= 0.98 )
				changes[vi] = { bc, bpar, s };
		}
	}

	// ---- write, where every use of the vertex has a slot for both bones ----
	for ( const auto& kv : changes )
	{
		const auto u = uses.find( kv.first );
		if ( u == uses.end() )
			continue;
		const Change& ch = kv.second;
		bool ok = true;
		for ( const Use& one : u->second )
			ok = ok && one.slots.count( ch.child ) && one.slots.count( ch.parent );
		if ( !ok )
			continue;
		const int64_t o = (int64_t)vstart + (int64_t)kv.first * kVvdVertex;
		vvd.Put<float>( o, (float)ch.weight );
		vvd.Put<float>( o + 4, (float)( 1.0 - ch.weight ) );
		vvd.Put<float>( o + 8, 0.0f );
		vvd.Put<int8_t>( o + 12, (int8_t)ch.child );
		vvd.Put<int8_t>( o + 13, (int8_t)ch.parent );
		vvd.Put<int8_t>( o + 14, 0 );
		vvd.Put<uint8_t>( o + 15, 2 );
		for ( const Use& one : u->second )
		{
			const uint8_t head[4] = { 0, 1, 2, 2 };
			for ( int q = 0; q < 4; ++q )
				vtx.Put<uint8_t>( one.at + q, head[q] );
			vtx.Put<int8_t>( one.at + 6, (int8_t)one.slots.at( ch.child ) );
			vtx.Put<int8_t>( one.at + 7, (int8_t)one.slots.at( ch.parent ) );
			vtx.Put<int8_t>( one.at + 8, 0 );
		}
		++changed;
	}

	// The copy's own name, so the engine caches it apart from the original.
	char name[64] = "sinvr/blade_vr.mdl";
	for ( int i = 0; i < 64; ++i )
		mdl.Put<char>( 0x0C + i, name[i] );

	if ( mdl.bad || vvd.bad || vtx.bad )
	{
		why = "the model files do not parse";
		return false;
	}
	if ( !changed )
	{
		why = "no finger vertices matched";
		return false;
	}
	return true;
}

// Runs on every launch: about half a megabyte read, and written only when the
// files there are not already exactly this.
inline Result Make( const std::filesystem::path& gameDir, int& changed, std::string& why )
{
	namespace fs = std::filesystem;
	const fs::path src = gameDir / L"SE1" / L"models" / L"characters" / L"Blade";
	const fs::path out = gameDir / L"SE1" / L"models" / L"sinvr";
	const wchar_t* const ext[3] = { L".mdl", L".vvd", L".dx90.vtx" };

	Bytes f[3];
	for ( int i = 0; i < 3; ++i )
		if ( !f[i].Load( src / ( std::wstring( L"blade" ) + ext[i] ) ) )
			return Result::NoSource;
	if ( !Reweight( f[0], f[1], f[2], changed, why ) )
		return Result::Failed;

	bool same = true;
	for ( int i = 0; i < 3 && same; ++i )
	{
		Bytes old;
		same = old.Load( out / ( std::wstring( L"blade_vr" ) + ext[i] ) ) && old.d == f[i].d;
	}
	if ( same )
		return Result::UpToDate;

	std::error_code ec;
	fs::create_directories( out, ec );
	// The .mdl last: the mod looks for that one, so a half-written set is not used.
	fs::remove( out / L"blade_vr.mdl", ec );
	for ( int i = 2; i >= 0; --i )
	{
		const fs::path to = out / ( std::wstring( L"blade_vr" ) + ext[i] );
		{
			std::ofstream w( to, std::ios::binary | std::ios::trunc );
			w.write( f[i].d.data(), (std::streamsize)f[i].d.size() );
			w.flush();
			if ( w )
				continue;
		}
		fs::remove( to, ec );
		why = "could not write to SE1\\models\\sinvr";
		return Result::Failed;
	}
	return Result::Made;
}

}   // namespace bladevr
