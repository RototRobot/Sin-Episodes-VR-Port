// Makes SE1/models/sinvr/blade_vr.* from the player's own blade.* at launch, and
// jessica_vr, elexis_vr and viktor_vr from theirs (body_character).
//
// A port of tools/hand_pose/blade_reweight.py -- the reasoning, the measured
// blend widths and the file layouts are documented there. KEEP THE TWO IN STEP:
// the outputs are byte-identical, and that is how this was checked. The result
// is derived from the game's own model, so it is never shipped, only made here.
//
// Every finger vertex in blade.mdl follows exactly one bone, so a bent finger
// tears the glove; this blends the joints. Only weights change. The originals
// are read, never written. Jessica's chest bones also get a stronger hold on
// their mesh, for the soft body, and both women get two glute bones (AddGlutes; that
// part is only here, not in the Python). All offsets come from files, so all are checked.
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

struct Use { int64_t at; std::map<int, int> slots; int64_t strip = -1; };   // a .vtx vertex, bone -> slot
struct Change { int child, parent; double weight; };

constexpr int kVvdVertex = 48;
constexpr double kSoftGain = 5.5;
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
						// A strip changes slots of the one bone table, and the rest carry
						// over from the strip before (checked on Viktor's two-strip body:
						// all 3185 of its vertices' slots agree). `hw` is bone -> slot.
						std::vector<std::map<int, int>> palette( (size_t)nstrip );
						std::vector<int> firstVert( (size_t)nstrip ), endVert( (size_t)nstrip );
						std::map<int, int> table;
						for ( int si = 0; si < nstrip && !x.bad; ++si )
						{
							const int64_t st = sg + soff + (int64_t)si * 27;
							firstVert[si] = x.I( st + 12 );
							endVert[si] = firstVert[si] + x.I( st + 8 );
							const int nbsc = x.I( st + 19 ), bsco = x.I( st + 23 );
							if ( !SaneCount( nbsc ) )
								return false;
							for ( int q = 0; q < nbsc && !x.bad; ++q )
								table[x.I( st + bsco + (int64_t)q * 8 )] =
									x.I( st + bsco + (int64_t)q * 8 + 4 );
							for ( const auto& t : table )
								palette[si].emplace( t.second, t.first );
						}
						for ( int vi = 0; vi < nv; ++vi )
						{
							static const std::map<int, int> kNone;
							const std::map<int, int>* hw = &kNone;
							int64_t strip = -1;
							for ( int si = 0; si < nstrip; ++si )
								if ( vi >= firstVert[si] && vi < endVert[si] )
								{
									hw = &palette[si];
									strip = sg + soff + (int64_t)si * 27;
								}
							const int64_t vo = sg + voff + (int64_t)vi * 9;
							uses[vertexindex / kVvdVertex + vertoffset +
								 x.Get<uint16_t>( vo + 4 )].push_back( { vo, *hw, strip } );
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

// ---- TWO GLUTE BONES, for the soft body -------------------------------------------
//
// Neither woman has any. Two bones that hold no skin (the hands' attachment points)
// become them, under the pelvis, and take a share of the skin there. The mod draws such
// a bone at kGluteThigh of the thigh's movement and the rest of the pelvis's, and the
// share is taken from those two in the same measure -- so at rest, in every pose, the
// skin is exactly where it was, and only what the mod adds to the bone moves it.
constexpr double kGluteThigh = 0.12;     // body_model.h has the same number
constexpr double kGluteMost = 0.9;
constexpr int kMaxSlots = 53;            // bones one strip can use on the graphics card

inline bool AddGlutes( Bytes& mdl, Bytes& vvd, Bytes& vtx, std::string& why )
{
	const int nb = mdl.I( 0x9C ), bi = mdl.I( 0xA0 ), nverts = vvd.I( 16 ), vstart = vvd.I( 56 );
	std::map<std::string, int> at;
	for ( int i = 0; i < nb; ++i )
		at[mdl.Str( (int64_t)bi + i * 216 + mdl.I( (int64_t)bi + i * 216 ) )] = i;
	const char* const need[5] = { "ValveBiped.Bip01_Pelvis", "ValveBiped.Bip01_L_Thigh", "ValveBiped.Bip01_R_Thigh",
								  "ValveBiped.Anim_Attachment_LH", "ValveBiped.Anim_Attachment_RH" };
	int bone[5];
	for ( int i = 0; i < 5; ++i )
	{
		const auto f = at.find( need[i] );
		if ( f == at.end() )
		{
			why = "a bone for the soft body is missing";
			return false;
		}
		bone[i] = f->second;
	}
	const int pelvis = bone[0];
	const auto Pos = [&]( int b, V3& p ) {
		double m[3][4];
		for ( int r = 0; r < 3; ++r )
			for ( int c = 0; c < 4; ++c )
				m[r][c] = mdl.Get<float>( (int64_t)bi + b * 216 + 96 + 16 * r + 4 * c );
		for ( int c = 0; c < 3; ++c )
			p[c] = -( m[0][c] * m[0][3] + m[1][c] * m[1][3] + m[2][c] * m[2][3] );
	};
	struct Vert { int n; int b[3]; double w[3]; V3 p; };
	std::vector<Vert> v( nverts );
	for ( int i = 0; i < nverts; ++i )
	{
		const int64_t o = (int64_t)vstart + (int64_t)i * kVvdVertex;
		v[i].n = min( (int)vvd.Get<uint8_t>( o + 15 ), 3 );
		for ( int k = 0; k < 3; ++k )
		{
			v[i].w[k] = vvd.Get<float>( o + 4 * k );
			v[i].b[k] = vvd.Get<int8_t>( o + 12 + k );
			v[i].p[k] = vvd.Get<float>( o + 16 + 4 * k );
		}
		for ( int k = 0; k < v[i].n; ++k )
			if ( v[i].b[k] == bone[3] || v[i].b[k] == bone[4] )
			{
				why = "a bone for the soft body is in use";
				return false;
			}
	}
	std::map<int, std::vector<Use>> uses;
	if ( mdl.bad || vvd.bad || !ReadUses( mdl, vtx, uses ) )
	{
		why = "the model files do not parse";
		return false;
	}
	V3 hip;
	Pos( pelvis, hip );
	// ---- which skin, and how much ----
	struct Share { int side; double g, pelvis, thigh; };
	std::map<int, Share> shares;
	for ( int side = 0; side < 2; ++side )
	{
		const double out = side ? -1.0 : 1.0;       // the left is +x; models face -y
		V3 leg;
		Pos( bone[1 + side], leg );
		const double wide = fabs( leg[0] - hip[0] );
		int rear = -1;
		for ( int i = 0; i < nverts; ++i )
		{
			const V3& p = v[i].p;
			const double x = ( p[0] - hip[0] ) * out;
			bool skin = false;
			for ( int k = 0; k < v[i].n; ++k )
				skin = skin || ( v[i].b[k] == pelvis && v[i].w[k] > 0.2 );
			if ( skin && x > 0.2 * wide && x < 1.3 * wide && p[2] > hip[2] - 4.0 && p[2] < hip[2] + 2.0 &&
				 ( rear < 0 || p[1] > v[rear].p[1] ) )
				rear = i;
		}
		if ( rear < 0 || v[rear].p[1] < hip[1] + 2.0 )
		{
			why = "no skin for the soft body";
			return false;
		}
		const V3 c = { hip[0] + out * 0.8 * wide, v[rear].p[1] - 1.5, v[rear].p[2] - 1.0 };
		for ( int i = 0; i < nverts; ++i )
		{
			const V3& p = v[i].p;
			const double x = ( p[0] - hip[0] ) * out, dx = ( p[0] - c[0] ) / ( 0.95 * wide ), dz = p[2] - c[2];
			const double d = dx * dx + dz * dz / ( dz > 0.0 ? 5.2 * 5.2 : 4.2 * 4.2 );
			if ( x <= 0.0 || d >= 1.0 )
				continue;
			double back = ( p[1] - hip[1] - 0.3 ) / 2.7;
			back = back < 0.0 ? 0.0 : back > 1.0 ? 1.0 : back;
			double wp = 0.0, wt = 0.0, other = 0.0;
			for ( int k = 0; k < v[i].n; ++k )
				( v[i].b[k] == pelvis ? wp : v[i].b[k] == bone[1 + side] ? wt : other ) += v[i].w[k];
			if ( other > 0.001 )     // three bones to a vertex, and the waist does not swing
				continue;
			double g = kGluteMost * ( 1.0 - d ) * ( 1.0 - d ) * back * back * ( 3.0 - 2.0 * back );
			g = min( g, min( wp / ( 1.0 - kGluteThigh ), wt / kGluteThigh ) );
			if ( g < 0.01 )
				continue;
			shares[i] = { side, g, wp - g * ( 1.0 - kGluteThigh ), wt - g * kGluteThigh };
		}
		// ---- the bone ----
		const int b = bone[3 + side];
		const int64_t o = (int64_t)bi + b * 216;
		const char* const name = side ? "sinvr_R_glute" : "sinvr_L_glute";      // shorter than what was there
		for ( size_t k = 0; k <= strlen( name ); ++k )
			mdl.Put<char>( o + mdl.I( o ) + (int64_t)k, name[k] );
		mdl.Put<int32_t>( o + 4, pelvis );
		double pm[3][4];
		for ( int r = 0; r < 3; ++r )
			for ( int q = 0; q < 4; ++q )
				pm[r][q] = mdl.Get<float>( (int64_t)bi + pelvis * 216 + 96 + 16 * r + 4 * q );
		// Turned as the pelvis is, so nothing but a place to work out.
		for ( int r = 0; r < 3; ++r )
		{
			const double local = pm[r][0] * c[0] + pm[r][1] * c[1] + pm[r][2] * c[2] + pm[r][3];
			mdl.Put<float>( o + 32 + 4 * r, (float)local );
			for ( int q = 0; q < 3; ++q )
				mdl.Put<float>( o + 96 + 16 * r + 4 * q, (float)pm[r][q] );
			mdl.Put<float>( o + 96 + 16 * r + 12, (float)( pm[r][3] - local ) );
			mdl.Put<float>( o + 60 + 4 * r, 0.0f );
			mdl.Put<float>( o + 44 + 4 * r, 0.0f );
		}
		mdl.Put<float>( o + 56, 1.0f );
		mdl.Put<int32_t>( o + 160, mdl.I( (int64_t)bi + pelvis * 216 + 160 ) );
	}
	if ( shares.size() < 20 )
	{
		why = "too little skin for the soft body";
		return false;
	}
	// ---- a slot in every strip that draws it ----
	std::map<int64_t, std::map<int, int>> strips;       // strip -> bone -> slot
	for ( const auto& s : shares )
	{
		const auto u = uses.find( s.first );
		if ( u == uses.end() )
			continue;
		for ( const Use& one : u->second )
			if ( one.strip < 0 || !one.slots.count( pelvis ) )
			{
				why = "the hips are drawn in a way this does not know";
				return false;
			}
			else
				strips[one.strip] = one.slots;
	}
	for ( auto& s : strips )
	{
		std::map<int, int>& slots = s.second;
		int top = -1;
		for ( const auto& t : slots )
			top = max( top, t.second );
		std::map<int, int> added;
		while ( top + 1 < kMaxSlots && added.size() < 2 )
			added[bone[3 + (int)added.size()]] = ++top;
		// Full (Jessica): a bone with a vertex or two gives up its place, and they go
		// with what is next to them.
		while ( added.size() < 2 )
		{
			std::map<int, std::vector<int>> held;
			for ( const auto& t : slots )
				held[t.first];
			std::vector<int> here;
			for ( const auto& u : uses )
				for ( const Use& one : u.second )
					if ( one.strip == s.first )
					{
						here.push_back( u.first );
						for ( int k = 0; k < v[u.first].n; ++k )
							held[v[u.first].b[k]].push_back( u.first );
						break;
					}
			int least = -1;
			for ( const auto& h : held )
				if ( slots.count( h.first ) && ( least < 0 || h.second.size() < held[least].size() ) )
					least = h.first;
			if ( least < 0 || held[least].size() > 4 )
			{
				why = "no room for the soft body's bones";
				return false;
			}
			for ( int i : held[least] )
			{
				int near1 = -1;
				double best = 1e9;
				for ( int j : here )
				{
					bool has = false;
					for ( int k = 0; k < v[j].n; ++k )
						has = has || v[j].b[k] == least;
					const double d = Norm( Sub( v[i].p, v[j].p ) );
					if ( !has && !shares.count( j ) && d < best )
					{
						best = d;
						near1 = j;
					}
				}
				if ( near1 < 0 || v[i].n != 1 )
				{
					why = "no room for the soft body's bones";
					return false;
				}
				int lead = 0;
				for ( int k = 1; k < v[near1].n; ++k )
					lead = v[near1].w[k] > v[near1].w[lead] ? k : lead;
				const int to = v[near1].b[lead];
				for ( const Use& one : uses[i] )
					if ( !one.slots.count( to ) )
					{
						why = "no room for the soft body's bones";
						return false;
					}
					else
						vtx.Put<int8_t>( one.at + 6, (int8_t)one.slots.at( to ) );
				v[i].b[0] = to;
				vvd.Put<int8_t>( (int64_t)vstart + (int64_t)i * kVvdVertex + 12, (int8_t)to );
			}
			added[bone[3 + (int)added.size()]] = slots[least];
			slots.erase( least );
		}
		// The strip's list, longer, at the end of the file. A slot given twice keeps
		// the last.
		const int64_t st = s.first;
		const int had = vtx.I( st + 19 ), from = vtx.I( st + 23 );
		std::vector<std::pair<int, int>> list;
		for ( int q = 0; q < had; ++q )
		{
			const int slot = vtx.I( st + from + (int64_t)q * 8 );
			bool replaced = false;
			for ( const auto& a : added )
				replaced = replaced || a.second == slot;
			if ( !replaced )
				list.push_back( { slot, vtx.I( st + from + (int64_t)q * 8 + 4 ) } );
		}
		for ( const auto& a : added )
		{
			list.push_back( { a.second, a.first } );
			slots[a.first] = a.second;
		}
		while ( vtx.d.size() % 4 )
			vtx.d.push_back( 0 );
		const int64_t end = (int64_t)vtx.d.size();
		vtx.d.resize( vtx.d.size() + list.size() * 8 );
		for ( size_t q = 0; q < list.size(); ++q )
		{
			vtx.Put<int32_t>( end + (int64_t)q * 8, list[q].first );
			vtx.Put<int32_t>( end + (int64_t)q * 8 + 4, list[q].second );
		}
		vtx.Put<int32_t>( st + 19, (int32_t)list.size() );
		vtx.Put<int32_t>( st + 23, (int32_t)( end - st ) );
		if ( vtx.Get<int16_t>( st + 16 ) < 3 )
			vtx.Put<int16_t>( st + 16, 3 );
	}
	// ---- the skin ----
	for ( const auto& s : shares )
	{
		const Share& h = s.second;
		int b[3] = { bone[3 + h.side], pelvis, bone[1 + h.side] }, n = 0;
		double w[3] = { h.g, h.pelvis, h.thigh };
		for ( int k = 0; k < 3; ++k )
			if ( w[k] > 0.0005 )
			{
				b[n] = b[k];
				w[n++] = w[k];
			}
		double sum = 0.0;
		for ( int k = 0; k < n; ++k )
			sum += w[k];
		const int64_t o = (int64_t)vstart + (int64_t)s.first * kVvdVertex;
		for ( int k = 0; k < 3; ++k )
		{
			vvd.Put<float>( o + 4 * k, k < n ? (float)( w[k] / sum ) : 0.0f );
			vvd.Put<int8_t>( o + 12 + k, (int8_t)( k < n ? b[k] : 0 ) );
		}
		vvd.Put<uint8_t>( o + 15, (uint8_t)n );
		const auto u = uses.find( s.first );
		if ( u == uses.end() )
			continue;
		for ( const Use& one : u->second )
		{
			const std::map<int, int>& slots = strips[one.strip];
			for ( int k = 0; k < 3; ++k )
			{
				vtx.Put<uint8_t>( one.at + k, (uint8_t)k );
				vtx.Put<int8_t>( one.at + 6 + k, (int8_t)( k < n ? slots.at( b[k] ) : 0 ) );
			}
			vtx.Put<uint8_t>( one.at + 3, (uint8_t)n );
		}
	}
	return !mdl.bad && !vvd.bad && !vtx.bad;
}

// Reweights the three files in place. `why` says what was wrong on failure.
inline bool Reweight( Bytes& mdl, Bytes& vvd, Bytes& vtx, const char* outName, int& changed,
					  std::string& why )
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
		why = "the .vvd has vertex fixups";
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

	// ---- Jessica's chest: her soft bones carry 14% at most, in the right places ----
	// but too weakly for the mod's springs to show. Scaled up, the other bones
	// giving way in proportion. Same bones, so the .vtx needs nothing.
	for ( int vi = 0; vi < nverts; ++vi )
	{
		const int64_t o = (int64_t)vstart + (int64_t)vi * kVvdVertex;
		const int n = min( (int)vvd.Get<uint8_t>( o + 15 ), 3 );
		for ( int k = 0; k < n && n > 1; ++k )
		{
			const int b = vvd.Get<int8_t>( o + 12 + k );
			if ( b < 0 || b >= nb || names[b].find( "Pectoral" ) == std::string::npos )
				continue;
			const double w = vvd.Get<float>( o + 4 * k );
			if ( !( w > 0.0 && w < 0.5 ) )
				break;
			const double nw = w * kSoftGain < 0.85 ? w * kSoftGain : 0.85;
			for ( int q = 0; q < n; ++q )
			{
				const double old = vvd.Get<float>( o + 4 * q );
				vvd.Put<float>( o + 4 * q, (float)( q == k ? nw : old * ( 1.0 - nw ) / ( 1.0 - w ) ) );
			}
			break;
		}
	}

	// The copy's own name, so the engine caches it apart from the original.
	char name[64] = {};
	_snprintf_s( name, sizeof( name ), _TRUNCATE, "sinvr/%s.mdl", outName );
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
// `folder` and `stem` name the source model, `outName` the copy.
struct Character { const wchar_t* folder; const wchar_t* stem; const char* outName; const char* who; bool glutes; };
inline const Character kCharacters[] = {
	{ L"Blade", L"blade", "blade_vr", "Blade", false },
	{ L"Jessica", L"Jessica", "jessica_vr", "Jessica", true },
	{ L"Elexis", L"elexis", "elexis_vr", "Elexis", true },
	{ L"Elexis", L"naked_elexis", "elexis2_vr", "Elexis's other outfit", true },
	{ L"CrimeLord", L"crimelord", "viktor_vr", "Viktor", false },
};

inline Result Make( const std::filesystem::path& gameDir, const Character& who, int& changed,
					std::string& why )
{
	namespace fs = std::filesystem;
	const fs::path src = gameDir / L"SE1" / L"models" / L"characters" / who.folder;
	const std::wstring name( who.outName, who.outName + strlen( who.outName ) );
	const fs::path out = gameDir / L"SE1" / L"models" / L"sinvr";
	const wchar_t* const ext[3] = { L".mdl", L".vvd", L".dx90.vtx" };

	Bytes f[3];
	for ( int i = 0; i < 3; ++i )
		if ( !f[i].Load( src / ( std::wstring( who.stem ) + ext[i] ) ) )
			return Result::NoSource;
	if ( !Reweight( f[0], f[1], f[2], who.outName, changed, why ) )
		return Result::Failed;
	// Without the glutes she is still good to play as.
	if ( who.glutes )
	{
		Bytes g[3] = { f[0], f[1], f[2] };
		if ( AddGlutes( g[0], g[1], g[2], why ) )
			for ( int i = 0; i < 3; ++i )
				f[i] = std::move( g[i] );
	}

	bool same = true;
	for ( int i = 0; i < 3 && same; ++i )
	{
		Bytes old;
		same = old.Load( out / ( name + ext[i] ) ) && old.d == f[i].d;
	}
	if ( same )
		return Result::UpToDate;

	std::error_code ec;
	fs::create_directories( out, ec );
	// The .mdl last: the mod looks for that one, so a half-written set is not used.
	fs::remove( out / ( name + L".mdl" ), ec );
	for ( int i = 2; i >= 0; --i )
	{
		const fs::path to = out / ( name + ext[i] );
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
