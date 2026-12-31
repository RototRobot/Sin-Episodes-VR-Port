// The VR settings menu's window: Dear ImGui, rendered into a square texture.
//
// This side knows nothing about VR or the engine. It is handed a table of
// settings (MenuItem) and, once a frame while the menu is open, a pointer
// position on the panel in 0..1 and a click; it lays the window out, renders it
// into a 768x768 premultiplied-alpha texture, and calls back to save a value
// whenever one changes. Placing that texture in the room, pointing at it and
// drawing it into the eyes is vr_settings_menu.h, on the mod's side.
//
// ImGui lives in its own translation unit (vr_menu_ui.cpp) so that nothing else
// in the mod has to see its headers.
#pragma once

#include <d3d9.h>

namespace sinvr {

enum MenuItemType
{
	kItemToggle,   // 0 / 1
	kItemSlider,   // float between lo and hi
	kItemInt,      // whole number between lo and hi
	kItemChoice,   // one of `choices`; the value is the index
};

struct MenuItem
{
	const char* page;      // the tab
	const char* group;     // a heading within the tab, or null
	const char* label;
	const char* key;       // the sinvr.cfg key it is saved under
	MenuItemType type;
	float lo, hi;
	const char* fmt;       // slider display, e.g. "%.0f deg"
	// Choices: display names, and the text written to the cfg for each.
	const char* const* choices;
	const char* const* values;
	int numChoices;
	bool restart;          // saved now, used from the next launch
	bool advanced;         // shown only with "Advanced settings: on"
	const char* tip;
	float ( *get )();
	void ( *set )( float );   // apply live; null for restart settings
	// Choices: the one already chosen, pressed again. The text to save, or null.
	const char* ( *again )( int ) = nullptr;
};

struct MenuInput
{
	bool pointerValid = false;
	float u = 0.0f, v = 0.0f;   // 0..1 across and down the panel
	bool click = false;         // the trigger, held
	float scroll = 0.0f;        // -1..1, positive scrolls up
};

// Called with the item and the text to write, e.g. "1", "0.35", "hmd".
// What the gun-hand ammo panel shows (render/hud_panel.h). -1: not shown.
struct HudAmmoView
{
	int clip = -1;
	int reserve = -1;
	int alt = -1;
	int grenades = -1;   // dots, five at most
	int clipMax = -1;    // a full magazine, for the bar along the bottom
};

// What the off-wrist panel shows. Bars: 0..1, or -1 for not shown.
struct HudWristView
{
	int health = -1;
	bool healthNumber = true;   // hardcore: the ring alone
	float air = -1.0f;
	float flashlight = -1.0f;
	float mutagen = -1.0f;
};

// The main and pause menus' column (render/menu_scene.h).
struct MenuButtonsView
{
	enum { kMax = 8 };
	const char* label[kMax] = {};
	int count = 0;
	int hover = -1;
	float pulse = 0.0f;                  // 0..1, the lit button's breathing
	IDirect3DTexture9* logo = nullptr;   // the game's own, or null
	const char* footer = nullptr;        // small text under the last button, or null
};

typedef void ( *MenuSaveFn )( const MenuItem& item, const char* text );
typedef void ( *MenuActionFn )();

class VRMenuUI
{
public:
	enum { kSize = 768 };

	void SetItems( const MenuItem* items, int count );
	void SetSave( MenuSaveFn fn ) { m_save = fn; }
	void SetRecenter( MenuActionFn fn ) { m_recenter = fn; }
	void SetAdvanced( bool* flag ) { m_advanced = flag; }
	void SetOpacity( const float* opacity ) { m_opacity = opacity; }

	// The tab showing, or null before the first frame.
	const char* ActivePage() const { return m_activePage; }

	// One frame: lay out and render into the texture. Render thread only, with
	// the device idle between draws (the post-eye slot). False if it could not.
	bool Frame( IDirect3DDevice9* device, const MenuInput& in, float dt, bool opening );
	IDirect3DTexture9* Texture() const { return m_texture; }

	// The VR HUD's ammo panel, drawn with the same ImGui into its own texture.
	enum { kHudW = 512, kHudH = 472 };
	bool HudFrame( IDirect3DDevice9* device, const HudAmmoView& v );
	IDirect3DTexture9* HudTexture() const { return m_hudTexture; }
	// The count label on a held magazine.
	enum { kWristW = 512, kWristH = 398 };
	bool WristFrame( IDirect3DDevice9* device, const HudWristView& v );
	IDirect3DTexture9* WristTexture() const { return m_wristTexture; }

	// The menu column: the logo on its plate, the buttons under it.
	enum { kMenuW = 1024, kMenuH = 1536, kMenuButtonX = 96, kMenuButtonsTop = 470 };
	bool MenuButtonsFrame( IDirect3DDevice9* device, const MenuButtonsView& v );
	IDirect3DTexture9* MenuButtonsTexture() const { return m_menuTexture; }
	// Button i of n, top and bottom, in the texture's pixels.
	static void MenuButtonRow( int n, int i, float& y0, float& y1 )
	{
		const float pitch = n > 7 ? 130.0f : 146.0f;
		y0 = (float)kMenuButtonsTop + i * pitch;
		y1 = y0 + pitch - 26.0f;
	}
	// The game's own typeface. Before the HUD's first frame.
	void SetMenuFont( const wchar_t* path );

	enum { kMagW = 256, kMagH = 236 };
	bool MagLabelFrame( IDirect3DDevice9* device, int count, int full );
	IDirect3DTexture9* MagTexture() const { return m_magTexture; }

	// The window's own close box was pressed this frame.
	bool CloseRequested() const { return m_closeRequested; }

	// Before a device Reset: everything in D3DPOOL_DEFAULT goes.
	void DeviceLost();
	void Shutdown();

	unsigned int Frames() const { return m_frames; }
	unsigned int Failures() const { return m_failures; }

private:
	bool EnsureDevice( IDirect3DDevice9* device );
	void Build( bool opening );
	void Item( const MenuItem& it );

	const MenuItem* m_items = nullptr;
	int m_count = 0;
	MenuSaveFn m_save = nullptr;
	MenuActionFn m_recenter = nullptr;
	bool* m_advanced = nullptr;
	const float* m_opacity = nullptr;
	const char* m_activePage = nullptr;
	IDirect3DDevice9* m_device = nullptr;
	IDirect3DTexture9* m_texture = nullptr;
	IDirect3DTexture9* m_hudTexture = nullptr;
	IDirect3DTexture9* m_magTexture = nullptr;
	IDirect3DTexture9* m_wristTexture = nullptr;
	IDirect3DTexture9* m_menuTexture = nullptr;
	bool RenderInto( IDirect3DDevice9* device, IDirect3DTexture9*& tex, int w, int h );
	// The HUD has an ImGui context of its own: sharing the menu's let a HUD
	// frame between two menu frames reset the pointer, so a held trigger became
	// a fresh click every frame on whatever the menu's pointer was over.
	bool EnsureHud( IDirect3DDevice9* device );
public:
	// Where the HUD art lives (sinvr_hud beside the dll): *.rgba from
	// tools/make_hud_textures.py. Without it the panels are plain boxes.
	void SetHudArtDir( const wchar_t* dir );
private:
	enum HudArtId
	{
		kArtWristChassis,
		kArtHealthLiquid,
		kArtAmmoBoxSockets,
		kArtAmmoBox,
		kArtGrenadeOn,
		kArtGrenadeOff,
		kArtBullet,
		kArtCount
	};
	void LoadHudArt( IDirect3DDevice9* device );
	void FreeHudArt();
	IDirect3DTexture9* m_art[kArtCount] = {};
	IDirect3DDevice9* m_artDevice = nullptr;
	wchar_t m_artDir[260] = {};
	int m_artLoaded = 0;
	void* m_hudCtx = nullptr;       // ImGuiContext*
	IDirect3DDevice9* m_hudDevice = nullptr;
	bool m_hudBackend = false;
	void* m_hudBig = nullptr;       // ImFont* in the HUD context
	void* m_menuFont = nullptr;     // ImFont* in the HUD context
	char m_menuFontPath[780] = {};  // UTF-8
	void* m_bigFont = nullptr;   // ImFont*: bold, large, for the HUD's numbers
	bool m_context = false;
	bool m_backend = false;
	bool m_open = true;
	bool m_closeRequested = false;
	unsigned int m_frames = 0;
	unsigned int m_failures = 0;
};

} // namespace sinvr
