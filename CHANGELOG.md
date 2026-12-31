# SiN Episodes: Emergence VR — Changelog

Changes since the last release, kept as they are made, for the next build's
release notes. Each entry says what it does, where to change it (VR menu page
and `sinvr.cfg` key), and whether it has been tested in the headset.

---

## Unreleased (since 2.1.0)

### Ideas for later (noted 2026-12-23)
- Gaze (head-centre) depth of field
- Ray tracing (seen in a Fallout: New Vegas mod)

### Version numbers
`X.0.0` massive changes, `0.X.0` smaller features, `0.0.X` small changes and bug
fixes.

---

## 2.1.0 (2026-12-31)

RototRobot played this build and accepted it for release. Items still marked
"not tested in the headset" were part of that play, but not reported on one by one.

- **No crouching on ladders.** Crouch there (turn stick down, the button, or the real
  thing) threw the player up the ladder: off the ground, the game draws the feet up to
  the head. *Tested: good.*

- **A pulled thing can be knocked off course.** Whatever it hits on the way to the hand
  loosens the pull by how hard the hit was: brushing past something it still arrives,
  meeting it squarely it goes where it was sent. Held up for too long, it drops. It can
  still be caught if it comes by. Code: `src/sinvr/sdk/hand_grab.h` (`Knocked`).
  *Tested: good.*

- **Third person: a calmer climb.** Hands and feet went round ten times a second on a
  ladder, to match the game's climbing speed; now 1.35 times at most. Climbing itself is
  as fast as before. Menu: View → Third person → Ladder climb speed (advanced);
  `third_person_climb_pace = 1.0`. *Tested: good.*

- **Ladders you can get onto.** Walk into a ladder and you are on it, wherever the
  gun points. The game only did that while aiming within 15 degrees of it and pushing
  dead straight, which in VR (gun aims, stick follows the head) almost never happened.
  On it, stick up is up and stick down is down, and a light push climbs slowly; at an
  end you step off to the map's own place for it; jump pushes off, away from it.
  Walking onto one from above climbs down until the stick is let go. Menu: Controls →
  Buttons → Easy ladders; `ladder_help = 1`. Keyboard climbing is unchanged. Code:
  `src/sinvr/sdk/ladder_assist.h`. *Checked offline in the game's own movement code on
  all 42 ladders in the maps: on from the front 414 of 420 tries, was 77. Tested: good.*

- **Third person: the character stays on the ladder.** It guessed at the ladder from
  the walls around it, again and again, so it could jump sideways or hang through the
  rungs. Where the rungs are is now read from the map file, once, and it hangs with
  its hands and feet on them. *Tested: good.*

- **Weapon wheel discs of golden syrup**: glossy, slowly shifting drops with a dark
  amber rim, highlights and bubbles, brighter under the hand; grey for a gun you do
  not have. Code: `src/sinvr/render/syrup.h`. *Tested: good.*

- **The pick-up glow is a sweep.** Instead of lighting up evenly, a golden band runs
  across the thing with a trail fading behind it, like a sonar; quicker and brighter
  once the grip has it. `grab_glow` as before. *Tested: good.*

- **Picking things up in the hand.** What the off hand would take glows.
  Touching it, grip takes it. Further off (up to `grab_reach` = 160 units, 4 m),
  grip and flick the wrist back, or pull the hand back, and it flies over in an arch.
  Keep the grip to catch it, or let go and grip again as it arrives. It sits in the
  palm and turns with the hand; letting go drops or throws it. The hand points along
  its fingers, `grab_point_pitch` = 20 degrees down (Use does too), and may
  point up to `grab_aim_help` = 10 degrees off. Only things the game lets you carry:
  doors, buttons, keypads, vehicles and health stations are used as before, and win
  when the hand points at them. Menu: Controls -> Picking up; `grab_in_hand`,
  `grab_glow`, `grab_hold`, `grab_pull`, `grab_reach`, `grab_aim_help`, `grab_point_pitch`.
  Before, the game kept a carried thing at least 60 units from the eyes, and dropped
  it when it touched the player: the "minimum distance". Code:
  `src/sinvr/sdk/hand_grab.h`, `src/sinvr/render/grab_glow.h`. *Tested: good.*

- **Play as Jessica, Elexis or Viktor** (menu: Body → Play as; `body_character =
  blade | jessica | elexis | viktor`). Hands, arms and full body, changed on the
  spot. Jessica and Elexis walk with the game's female animations
  (`female_shared`), Viktor and Blade with the male set. Blade's gun grips work
  for everyone: the women's fingers start from his rest pose. Sleeves, trouser
  cuffs and coat tails follow the limbs. The voices and story stay Blade's.
  *Tested: switching works.*
  - The launcher makes `jessica_vr`, `elexis_vr` and `viktor_vr` beside
    `blade_vr`, from the player's own files.
  - **For the release:** `uninstall_sinvr.bat` deletes only
    `SE1\models\sinvr\blade_vr.*`; it must delete the other three as well.

- **Full body: a proper neck, and a lean.** The body hangs further below your
  eyes (`body_neck_length` = 9 units, was 5), from a pivot where a real head
  turns, so nodding no longer lifts the chest into your face. Looking down leans
  the torso back from the hips (`body_look_lean` = 12 degrees). The legs are
  fitted between the hips and the floor, so the feet stay on it, in a crouch too.
  Menu: Body → Neck length, Lean back when looking down. Replaces
  `body_lean_back`, which is now ignored. From the Tomb Raider: Legend mod's
  full-body guide. *Tested: looks good.*

- **Soft body for Jessica and Elexis** (full body only). A slow spring on each
  chest bone, set off by starting, stopping, turning, crouching and steps. It
  moves further up and down than sideways, squashes and stretches with its volume
  kept, and settles over about two seconds to exactly the old pose. Snap turns
  and teleports do not set it off. Menu: Body → Soft body (see the amount, below). Jessica's
  chest bones held only 14% of their mesh, too little to see, so the launcher
  strengthens them in `jessica_vr`. Code: `src/sinvr/render/soft_body.h`.
  *Tested: good.*

- **PS4 controller, with gyro aiming.** Read directly, by cable or Bluetooth:
  buttons, sticks, vibration and gyro, no Steam Input needed (with it on, the two
  count as one pad). Turning the pad moves the gun off where you look;
  `gamepad_gyro = off | aim | always` (aim = while the sights are up),
  `gamepad_gyro_speed` = 1.5, `gamepad_gyro_range` = 60 degrees (25 felt like a
  wall). `gamepad_gyro_move` = 0.6 swings the hand with the turn, like an arm; the
  pad cannot tell where it is in the room, only how it is turned. A click of the
  touchpad centres it. Turning your whole body with the pad is not counted twice,
  and drift is measured whenever the pad is still. Menu: Controls → Gamepad.
  Also fixed for every gamepad: the aim no longer drifts up to 12 degrees off while
  a menu is open. Code: `src/sinvr/input/ds4_pad.h`. *Tested over Bluetooth: good, 0.6
  stays the default. By cable is untested.*

- **Crouching with the full body no longer sinks into the floor.** The body folds
  as you go down -- hips back, chest forward -- and the legs are solved from the
  hips to the planted feet, at any depth, by button or for real. Two causes: the
  upright body's hips were at floor level in a crouch, and a physical crouch put
  the floor 36 units too high (the dropped magazine used the same floor). Standing
  is unchanged. Code: `Fold` and `SolveLegs` in `src/sinvr/render/body_model.h`.
  *Tested: good.*

- **Views: first person, third person, board** (menu: View -> Play in;
  `third_person` = 0 | 1 | 2; Ctrl+Alt+F8 or d-pad down goes round). In third person
  and board the character moves by full-body ANIMATION instead of copying the
  player: idle, armed stance, walk in eight directions, run, a proper crouch,
  take-off, hang and landing, ladders. It turns by itself (`third_person_free_turn`),
  aims at what the hand or gaze points at, with aim help (`third_person_aim_help`),
  and everything done by hand is on a button. The board multiplies head movement and
  eye distance so the character is `board_size` = 15 cm tall (`board_distance`,
  `board_height`, `board_walls`). The earlier behaviour, the character copying head
  and hands, is `third_person_mirror` = 1. Code: `render/body_anim.h`,
  `render/third_person.h`, PuppetFrame in `dllmain.cpp`. *Offline checks only; not
  yet tested in the headset.*
  - Most clips are read from the player's own game files. Six come from
    `sinvr_anims.bin` (woman's walk, run, armed run, ladder; its two idles are no longer used), made from
    the Meshy animation pack by `tools/animations/export_clips.py`.
  - *Tested: mostly works.* A lowered pistol bent the support wrist 100 degrees and
    broke the arm; it is now carried in one hand beside the leg, and the other hand
    comes to it when it is raised or reloaded (`LetGo` in `body_model.h`). *Untested.*
  - **For the release:** `sinvr_anims.bin` ships (checked by RototRobot: Meshy allows
    non-commercial use, which this mod is); `make_release.py` copies it.
    `uninstall_sinvr.bat` must delete it.
  - Ladders: the character is on the rungs, centred on the ladder and facing it,
    instead of about a metre to one side (the climb clip was recorded off its own
    middle). The game's own move type says when you are on one. The free hand
    climbs; the gun stays in the other. *Not tested in the headset.*
  - Standing still is the game's plain arms-down stance for everyone. The women
    run with the game's female upper body, and stoop less with a gun up; before,
    men and women shared one run. *Not tested in the headset.*

- **Third person and board: the headset is only the camera.** Walking or ducking in the
  room moves the view and no longer the character (it dragged them off ladders). Going
  back to first person puts your head over the player again. The mirror mode still
  follows your body. *Not tested in the headset.*
- **The character's own melee swing** in third person and board. The game's swing is made
  for a gun with no body behind it, and pulled the arms out of their shoulders. Shoulders
  no longer take the hand's twist, the shoulder blade follows a raised hand, and the
  elbow swings to keep the arm whole. *Not tested in the headset.*
- **Head and eyes follow the crosshair** in third person and board; when that is behind
  the character they look at you. Before, the eyes used the last NPC's target. The face
  is a neutral one. *Not tested in the headset.*
- **A calmer gaze** in third person and board: the crosshair has to be behind the
  character for 2 seconds before they look round at you. The eyes move first and the
  head only when they cannot reach; they lag behind you, ignore small movements and
  glance away now and then. *Not tested in the headset.*
- **Easter egg:** choosing Elexis again in Body -> Play as, while playing as her, swaps
  to her outfit from one of the game's scenes, and back (`body_character = elexis2`).
  The launcher makes `elexis2_vr`; its hips have no room for the glute bones. **For the release:** the uninstaller must delete it.
  *Not tested in the headset.*
- **Draw distance** (Graphics > Rendering, `draw_distance`): props fade out at distances
  the maps set, some as near as 600 units. Original, 1.5x (the default), 2x, 3x or
  no limit. Tested in the headset.
- **Use no longer moves the aim**: holding the off-hand grip turned the whole aim to the
  head, taking the laser dot and any shot off the gun. *Not tested in the headset.*
- **VR settings menu is solid at Opacity 1.** It was added to the scene like light, washed
  out and see-through whatever `vr_menu_opacity` said. *Tested: good.*
- **Weapon wheel in the board view:** the guns sit in their circles again.
  *Tested: good.*
- **VR settings menu** reorganised: 67 of 163 settings show at first, on seven tabs. The
  "Advanced settings" button brings back the rest, with fine tuning in folded groups and
  the Holsters and Menu tabs. Tested in the headset.
- **Walking**: a light push of the move stick (or a gamepad's) walks, more speeds up and a
  full push runs; before, any push ran. Half pushes on a diagonal now move you too.
  Comfort > Moving > Light push walks, `controller_walk`. *Not tested in the headset.*
- **Copy my movements** (third person): the arms now hold together as in the animated
  view (shoulder blade, elbow, no wrung shoulder), and give a little when your reach is
  longer than the character's. Crouching with the button there is 15 units higher, a
  crouch rather than sitting on the floor; ducking for real is copied as before. *Not
  tested in the headset.*
- **Melee fixed** in third person and board: one press was counted as many swings, and
  each started the blow over, so the hand only twitched. *Not tested in the headset.*
- **One jump button** on the VR controllers: the lower button (A or X) on the hand that
  turns. The other lower button now does nothing. *Not tested in the headset.*
- **Soft body: glutes, and one amount** for Jessica and Elexis. Menu: Body -> Soft body
  (`body_soft_amount` = off, low, medium, high, ultra; high is what the chest had). It
  replaces the two sliders; `body_soft_angle` and `body_soft_squish` stay in the cfg as
  what high means. *Not tested in the headset.*
  - The launcher adds the two bones when it makes `jessica_vr` and `elexis_vr` (not in
    `blade_reweight.py`); it rebuilds older ones by itself.

---

## 2.0.0 (2026-12-23)

### Fixed in the last test before release
- **Ammo panel upside down for right-handed play.** Its text ran towards the
  fingers for both hands; on a right hand it must run towards the elbow.
  *Tested.*
- **Off-wrist health panel** sat about 2 units off, across the wrist, for
  right-handed play (`hud_wrist_up` was not mirrored). *Untested.*
- **Blade's gun hand is drawn with no gun in it** (the intro): it follows its
  controller like the off hand, finger tracking included. *Tested.*
- **No hand markers while Blade's hands are shown** (`hand_marker = auto`), for
  upgraded settings files too. *Tested.*
- **Soft lock in the intro.** Walking about while strapped to the table moved
  the frozen player's body, which pulled the view back and could leave Jessica
  short of the trigger that frees you. The body now stays put while the game has
  the player frozen. *Tested.*
- **Use and carrying follow the off hand** (`use_from_hand`, on). Use takes what
  the off hand points at or touches, else what you look at, and a carried object
  (an antigen canister) follows the off hand instead of the gun. *Tested.*

### New defaults and packaging
- **Blade's hands and single-pass stereo are on by default** (`body_proof` 0 → 2,
  `single_pass` 0 → 1).
- **The launcher makes `blade_vr`** from the player's own game files at each
  launch (`src/launcher/blade_vr.h`, a port of `blade_reweight.py`; the output is
  byte-identical). Written only when it differs.
- `sinvr_grips.ini` (the hand poses) now ships, from `assets/`.
- `dxvk-patch/sinvr-dxvk-3.1.patch` is the complete DXVK change, single-pass
  included.
- Releases are assembled and checked by `_internal/make_release.py`.

### OpenXR
- **OpenXR support, beside OpenVR.** `vr_runtime = openvr` (default) `| openxr |
  auto`; needs a game restart. `openxr` uses the runtime registered for 32-bit
  programs, or Virtual Desktop's if none is; `auto` uses OpenXR only when that
  runtime is not SteamVR's. If OpenXR cannot start, the mod falls back to OpenVR
  and sinvr.log says why. `xr_runtime_json` forces one runtime. Releases must now
  include `openxr_loader.dll` (Apache-2.0, needs a notice) and a matching
  `d3d9.dll`. Index controllers use an unmeasured hand offset. First headset
  test: the session ran, but there was no head tracking, controls or proper
  stereo. The mod had attached before the engine finished starting (OpenXR
  delays it ~3 s) and gave up on the game's view for good. It now waits for the
  engine and retries the view. *Tested on SteamVR's runtime with a Reverb G2.*

### Gamepad
- **The game can be played with a gamepad** (Xbox-style; others through Steam
  Input). `input_device = auto` (default) `| motion | gamepad`; menu: Controls ->
  Gamepad. Auto follows whichever was used last, starting with motion controllers.
  You aim by looking: the gun is held in front of you and its shots land on what
  you look at. Buttons can be changed (`gamepad_a` ... `gamepad_start`).
  Also `gamepad_crouch_toggle`, `gamepad_zoom_toggle`, `gamepad_deadzone`,
  `gamepad_rumble`, `gamepad_gun_forward/side/down`. Menus: look at an entry or
  step with the stick or d-pad. Health and air sit low in the view; reloading uses
  the game's own animation; no holsters, belt or swinging. First step towards third
  person. Code: `input/gamepad.h`, a backend that wraps the real one. Mapping,
  switching and aim maths checked in a test program. *Tested.*
- **Zoom raises the gun's real sights to one eye** (`gamepad_aim_eye`), on a
  gamepad, instead of the game's zoom pose, which moved a left-hander's gun away
  from the middle. Works with the rifle's scope and the shotgun's red dot.
- **Inspect** (left stick click) holds the gun up to show the ammo display; reload
  then takes the magazine out to look at, and puts it back.
- Select: twice for the VR settings, held to recentre. D-pad picks a gun directly.
- The game's reload and melee animations play on a gamepad even when they are
  turned off for motion controllers (`gamepad_animations`). *Buttons, zoom, reload
  animation, inspect and magazine check tested.*

### Menus
- **The main menu is a room, and the pause menu matches it.** The game's flat
  backdrop planes are replaced by a curved wall round you with the same art, a
  tiled floor and a lit platform. The character stands on it life size, about
  2.7 m away instead of 0.7 m. The entries are one curved column of buttons
  under the logo, with a laser and a ring for a pointer; they show whatever the
  game's own list would and run its own commands, and pointing at one still
  makes the character react. Paused: the same buttons straight ahead over the
  dimmed level. New game, load and options windows are still the game's own.
  Keys: `menu_modern` (1; 0 = the old menu), `menu_character_distance`,
  `menu_eye_height`, `menu_buttons_distance`, `menu_pause_dim`. Needs
  `sinvr_menu/` beside `sinvr.dll`. Drawing and pointer maths checked in an
  offscreen test. First headset test: the look is good. Fixed after it
  (*tested*): moving a stick dropped back to the old head-locked
  list (the "stick means gameplay" check now asks the engine whether its menu is
  up; this also applies with `menu_modern = 0`); the pause backdrop vanished in
  some directions; the game's own dark rectangle is hidden; the column was
  see-through and washed out; the logo stands free, with a plate only behind
  EMERGENCE. Small white text under the main menu's buttons gives the version
  and the VR runtime in use (*tested*); sinvr.log also has the build number
  (compile date and time).

### Effects
- **Muzzle flash and tracers follow the gun.** The flash's position was worked
  out between frames, where the engine still scaled it away from the eye; the
  gun and world fov are now matched all frame (`viewmodel_fov_match`). Your own
  tracers started beside your eye (stock engine behaviour) and now start at the
  point the bullet leaves the gun (`shot_from_gun`). *Tested.*

### VR body
- **Blade's hands and arms** on the controllers (`body_proof = 2`). Fingers follow
  SteamVR finger tracking. The gun hand copies the game's animated hand around
  each gun. Both arms are solved with IK from an estimated shoulder.
  *Tested.*
- **Hand pose tool** (`tools/hand_pose`) for posing the grip on each gun and
  tuning Blade's skeleton. *Tested.*
- **Body visibility levels**, live in the menu: Hands, Hands and forearms, Arms
  (default), Full body (torso and legs hang from the estimated neck; the head is
  never drawn). Menu: Body → Shown. `body_show = hands | forearms | arms | full`.
  *Tested.* Full body: the legs keep a standing pose and foot height is not
  matched to the floor yet.
- **Body faces its own way, separately from the head.** Holsters, the magazine
  pouch, the melee and reload zones and the shoulders follow an estimated body
  instead of turning with every glance. The head may turn up to 40° before
  dragging the body round, and the body settles over 1.5 s, steered by the hands
  when both are out in front. Menu: Body → Body turning. Keys:
  `body_yaw_tracking`, `body_twist_max`, `body_turn_seconds`, `body_turn_hands`,
  `body_neck_back`, `body_neck_down`. *Tested.*
- **Walking legs in full body:** Blade's legs walk, run and crouch-walk in eight
  directions using the game's own human animations (`male_shared`), read from the
  player's install at startup (nothing from the game is shipped). The pose blends
  by your speed and direction over the ground (stick and room-scale), with the
  standing or crouched idle when you stop. Feet are not matched to the floor yet.
  Keys: `body_legs_walk` (1), `body_legs_run_speed` (160 u/s),
  `body_legs_rate_max` (1.3). First test: works; the cycle played ~2x fast (the
  game moves at 210-260 u/s, the clips at 60-126) so its rate is now capped at
  1.3x, and backing up no longer uses the backward run, whose feet kick out in
  front. *Tested.*
- **Planted feet and leaning (full body):** the feet stand on a spot in the
  room; moving your head less than `body_lean_step` (8 units, ~20 cm) leans the
  body over them instead of sliding the legs, and past it the feet step after
  you, driving the walk animation. Stick movement carries the feet as before
  (the legs now read speed from the feet, not the neck). Looking down leans the
  body back up to `body_lean_back`. `body_lean_max` (16) caps the
  lean. The walking-leg fixes above tested good. Planting tested good; the
  look-down lean read as a lean FORWARD (the whole body tilted rigidly about
  the neck, so the feet swung). The body is now three pieces: pelvis and legs
  upright on the planted feet, the waist (Spine, Spine1) bending at the hip to
  reach the neck, and the chest (Spine2 up) curling back up to `body_lean_back`
  (default 20 degrees) when looking down. *Tested.*
- **Near clip 7 -> 2 units (`vr_near_clip`):** the game's near plane (~13 cm)
  cut through the chest when looking down and through a gun held close to the
  face. Only lowers the game's value. *Tested.*
- **Wrists bend.** Off hand up to 70° (`body_wrist_max_off`), gun hand up to 45°
  (`body_wrist_max`, previously 15). Menu: Body → Arms. *Tested.*
- **Off hand moved back** 2 units on the controller (`body_hand_forward` −3 → −5).
  *Tested.*
- **Shoulder width** default 6.5 → 8.6 (`body_shoulder_out`), the user's tuned
  value. *Tested.*
- Turning the VR body on or off still needs a restart; what is shown does not.
- **Generated model:** `blade_vr.mdl` is generated on the user's machine from their
  own game files by the shipped generator. Never ship the model itself.

### Weapons
- **Manual reloading:** pull the magazine from a pouch at your side and seat it in
  the gun. Menu: Weapons → Reloading. *Tested.*
- **Holstered pistol** shown on the hip when another gun is out
  (`holster_show_pistol`). It was drawn at the grab zone's centre, which for
  left-handed play is about 50 cm behind you; it now sits on the gun hand's hip,
  inside the zone. *Tested.*
- **Weapon wheel:** hold the off hand's upper button, point at a gun, let go.
  Shows ammo for each gun (`weapon_wheel`). *Tested.*
- **Scattergun red dot:** a red dot in the ring sight on the shot's line, seen only
  when looking down the sight. Menu: Weapons → Sights. Keys: `red_dot`,
  `red_dot_size`, `red_dot_brightness`. *Tested.*
- **Working assault rifle scope:** look into the scope for a live magnified view
  with a reticle, in place of the painted purple lens. It renders only while your
  eye is behind the scope (about one extra eye's cost, ~3–6 ms). Menu: Weapons →
  Sights. Keys: `scope`, `scope_magnification` (default 4×). *Tested.*
- **Three-point aiming** (scattergun and rifle): held two-handed, bring the gun
  hand back to your shoulder and the gun aims from the shoulder to the front hand,
  like a stock in the shoulder. **Off by default.** Menu: Weapons → Two hands.
  Keys: `three_point_aim`, `three_point_reach` (11), `three_point_shoulder_out`
  (2.6), `three_point_shoulder_down` (8). *Tested.* Only the aim uses the
  shoulder; the gun model is not pinned to it yet.
- **Floating reload rounds hidden:** the scattergun's spare shell and the rifle's
  grenade, carried by the game's hidden off hand, are hidden unless they are at
  the gun; the rifle's grenade is always hidden. Scattergun shell *tested*, rifle
  grenade *untested*.
- **Immersive grenades:** the grenades you carry hang in a row on your belt (up
  to five), so the belt is the ammo count. Reach one with the **off hand** and
  squeeze the grip to take it, then swing and let go to throw. The throw goes
  mostly where you look, turned part of the way towards your hand's swing (more
  for up/down than for left/right). The game's throw speed is fixed. Menu:
  Weapons → Grenades: Immersive (belt) or Button (hold the gun hand's grip, the
  old way); Holsters → Grenade belt: up/down, left/right, forward/back, rotation.
  Keys: `manual_grenades`, `grenade_belt_up`, `grenade_belt_side`,
  `grenade_belt_forward`, `grenade_belt_rotation`, `grenade_grab_radius`,
  `grenade_hand_aim`, `grenade_hand_pitch`, `grenade_press_seconds`,
  `grenade_toss_speed` (a release slower than this puts the grenade back on the
  belt, *tested*). Belt drawing
  *tested*; off-hand grab and throw *tested*. The grenade in the hand uses the
  pose tool's `frag_grenade` pose (fingers and grenade placement), *tested*.
- **Two-handed grab spot from the pose tool:** each gun's foregrip is now where
  its `support` hand sits in `sinvr_grips.ini`, and the grab compares your palm
  with that palm, instead of hand-typed points against the controller. The point
  is measured from the drawn gun while you hold it one-handed. A cfg
  `two_handed_grip_*_<gun>` line still wins for that gun.
  `two_handed_grip_from_pose = 1` (0 = the old built-in points). A press that
  just misses (within 2.5× the radius) logs where your hand was in the gun hand's
  frame. *Tested.*
- **Magazine pull and seat use the pose tool too:** pulling the seated magazine
  measures your palm against where the `mag_<gun>` pose puts it on that
  magazine. Seating measures the magazine in your hand against the well, not your
  palm. `manual_reload_seat_radius` keeps its meaning (4). *Tested.*
- **Fixed: magazine dropping out again after a quick reload.** The scattergun's
  reload is two sequences (`reload_start`, `clip_reload1`). Seating before the
  game reached the second one read it as a new empty-clip reload. Now only a
  step into a reload counts, and reload sequences within 3 s of your request are
  ignored. *Tested.*
- **Fixed: letting go of the foregrip pulled the magazine out.** On the rifle the
  press that released the foregrip next to the magazine also grabbed the
  magazine. *Tested.*
- **Grab spots shown with the zone boxes** (`zone_boxes_visible = 1`): cyan is the
  foregrip reach, orange is the magazine pull reach, yellow is the well while
  holding a fresh magazine, white dot is the palm being measured. *Untested.*
- **Curved grenade belt:** the grenades bend round the waist instead of sitting
  in a straight row, each one facing out from the curve. Menu: Holsters →
  Grenade belt → Curve. `grenade_belt_curve` (degrees per grenade, 12; 0 =
  straight). *Tested.*
- **Zoom button off by default** (`turn_stick_zoom` 1 → 0): the game's zoom only
  swung the pistol across, and the rifle's scope now works instead.

### HUD (in progress)
- **Hardcore style finished (stage 7):** health shows without its number, there is
  no ammo display on the wrist and no counts on the weapon wheel, and the arrows
  showing where a hit came from are hidden. The only ammo count is on a magazine
  in your hand. The red hurt tint, poison overlay, subtitles and radio stay.
  Hiding the arrows needs `hud_panel_routing = 1` (default). *Tested.*
- **HUD style** setting: Vanilla, Immersive (default) or Hardcore. Menu: HUD page.
  Key: `hud_mode`. In Immersive and Hardcore the game's own health, ammo and
  grenade HUD is hidden (`hidehud 8`; subtitles, hints and the radio stay).
  *Untested.*
- **Ammo panel on the gun hand** (Immersive only): on the inside of the gun hand's
  wrist, read along the forearm. It shows once the wrist is turned to face you
  (within `hud_ammo_show_angle`, default 35°). It has the magazine large, carried
  rounds and the alt ammo (the rifle's grenades). It shows five grenade dots only
  with Button grenades, since belt grenades count themselves. Position and size:
  HUD page. Keys: `hud_ammo_forward`, `hud_ammo_up`, `hud_ammo_out`,
  `hud_ammo_size`. Panel *tested*; rotation and show angle *untested*.
- **Magazine count label:** a blue box with the rounds shows beside any magazine
  in the off hand: a fresh one from the pouch shows what it will hold once seated,
  one pulled from the gun shows what is left. Not in Vanilla. *Untested.*
- **Pull the magazine out to check it:** squeeze the off-hand grip at the gun's
  magazine (with manual reload on, not while holding the foregrip). It comes out
  into the hand with its count; let go and it goes straight back in. The gun
  will not fire meanwhile. *Tested.*
- **Magnum magazine slides in its well:** near the gun the magnum's magazine runs
  along the well (up to 5 units) when pulled out or pushed in, instead of jumping
  to the hand. The scattergun and rifle have no well and are unchanged. Pulling
  out *tested*.
- The magazine label only shows with the magazine held up roughly upright in
  front of you, and both the label and the ammo panel fade in over 0.2 s.
  *Tested.*
- **Fixed: settings menu invisible with the game's HUD hidden.** The belt
  grenades' glow hide left a "skip this material" flag set until the game's next
  material bind. With the game's HUD hidden there was none before our overlays,
  so the menu panel's ImGui drawing was skipped; only its laser showed. The flag
  is now cleared when the glow hide ends and before our overlays draw. The HUD
  panels also got an ImGui context of their own, and the log says why the menu
  closed. *Untested.*
- **Game HUD routed element by element (stage 4):** the vanilla 2D HUD was one
  layer, so moving it into view moved the full-screen effects and the
  subtitles too. vgui's PaintTraverse is hooked (VGUI_Panel009 slot 40, proved
  byte-exact against this vgui2.dll at install, else left off) and each element
  routed as it paints: the damage / poison-damage / zoom overlays and the 1x1
  screen-effects window (fades, white-outs, flashes) cover the whole view
  untouched; the subtitles (HudCloseCaption) get their own placement below the
  middle of the view, following the head (`hud_caption_down` 20 deg,
  `hud_caption_size` 1.0 -- 0.55 was too small to read, menu: HUD > Subtitles); in Immersive / Hardcore the
  vanilla health, ammo, grenades, air / poison timers and pickup notices are
  not painted, so `hidehud` stays 0 and the damage indicator works there too.
  `hud_panel_routing 0` restores the single panel. Routing, damage and heal
  *tested*. Follow-ups after testing, *untested*:
  - `HudBloodSplat` (the heal / death red) routed to the whole view; any other
    screen-sized panel that is not routed is named in the log.
  - Subtitles: the game's caption font is a fixed 18 px (<1% of a headset
    render), so the caption box is narrowed to `hud_caption_width` (0.5 of the
    view) and the text scaled by `hud_caption_size` (now 2.6).
  - The hint box (control tips) placed `hud_hint_above` (14 deg) above the
    subtitles instead of at the far right.
  - The anchored HUD's clamp is applied from the head and the same shift given
    to both eyes, so it keeps its stereo depth when pinned looking down.
  - Subtitles at 2.6 *tested* readable; hints too big, now `hud_hint_size` 1.3.
  - `HudBloodSplat` is not a panel in this build. The heal / hurt / drown tints
    are the engine's screen fade (its own Ortho window, near plane -99999);
    that window is now left untouched -- whole view -- like the 1x1 one.
  - Still splitting looking down: the anchor sits ~75 units out, behind the
    gun it is drawn over. `hud_anchor_depth` (28) shows it nearer for stereo
    only, same place in view. Menu: View > HUD > HUD depth.
- **HUD art:** the panels are drawn with the user's own art
  (`assets/hud_source`): the ammo panel in the metal ammo box (with five lit
  grenade sockets when grenades are not on the belt, the plain box otherwise),
  glowing numbers, a bullet icon for alt ammo and a segmented magazine bar in
  the bottom slot; the magazine label in the plain box; health as red liquid
  behind the vitals chassis glass, air and mutagen in its side tubes (air shows
  full at rest). `tools/make_hud_textures.py` cuts the art into
  `sinvr_hud/*.rgba`, loaded at run time; missing files fall back to plain
  boxes. Sizes after testing: ammo panel 3.1 with the user's layout (bullet and
  alt count centred on top, a large magazine/carried centred below, shrunk to
  fit), wrist panel 3.8 at the wrist (-7), magazine label kept square. Art *tested*; new sizes
  *untested*.
- **Off-wrist health panel (HUD stage 3):** turn the off wrist towards you to see
  a round health gauge that fills from the bottom like a flask (number in the
  middle in Immersive, none in Hardcore), with thin upright bars beside it for
  air (under water) and mutagen (when poisoned); no backing. Place, tilt, size and show angle are on the HUD page
  (`hud_wrist_*`). Air and mutagen are the game's `m_breathTimer` /
  `m_poisonTimer`, 0..1 of what is left (air goes below 0 while drowning). The
  game's own air and mutagen bars, which `hidehud` does not cover, are hidden
  by material while the VR HUD is on. Air bar, rotation and vanilla hiding
  *tested*; the round gauge *untested*; mutagen untested.
  (SiN Episodes has no flashlight, so there is no flashlight bar.)
  `hud:` lines).

- **Radio caller's face brought into view:** the small portrait of whoever is
  talking on the radio (the game's `HudPoliceRadio`, top-left corner of the flat
  screen) now sits up and to the left of where you look and follows your head.
  Menu: HUD → Radio caller. Keys: `hud_radio_size` (1.6), `hud_radio_left` (24°),
  `hud_radio_up` (16°). *Tested.*
- Stage 5 dropped: the full-screen heal/hurt tints and the hit-direction arrows
  already cover it.

### Performance

- **Scope pass renders only the scope (2026-12-22):** it used to render the
  whole eye-sized frame (2524x2468, 4x MSAA, per-sample shading) and keep a
  768 square from the middle. It now shrinks the View_Render rect to a
  `scope_resolution` (768) high region at the backbuffer's aspect, so the
  engine sets a viewport that size; the frustum is unchanged. `scope_rate 2`
  renders the scope every other frame. The heartbeat's `scope:` line reports
  the size, the rate, and `scope-sized` or `WHOLE FRAME` for the region.
  *Tested 2026-12-22: the scope-sized region showed the wrong part of the
  world, and saved little (6.2 -> 5.4 ms): the pass is CPU-bound.* The region
  is switched off again (the rect is not handed over); `scope_rate` now
  defaults to 2, which halves the CPU cost. *Rate 2 untested.*
- **Forced alpha-to-coverage (2026-12-22):** the DXVK fork gains
  `d3d9.forceAlphaToCoverage`: alpha-to-coverage on every opaque
  (non-blended) alpha-tested draw on a multisampled target, re-evaluated when
  alpha test or alpha blend changes. Set by the launcher from
  `dxvk_alpha_to_coverage` (template default 0). The cheap alternative to
  `dxvk_sample_rate_shading` for grate / fence shimmer. *Untested.* Needs the
  new d3d9.dll AND the new launcher. Release: d3d9.dll needs the name scrub.
  *Tested: fences still shimmered*, and frame times did not move with
  per-sample shading off -- combat is CPU-bound, so per-sample shading is back
  on and A2C off. The option stays in the fork, off.
- Review and ranked plan: `PERFORMANCE_PLAN.md`.
- **Single-pass stereo, phase 0 (2026-12-22):** `render/sps_probe.h`, two
  measurements, both off by default:
  - `perf_profile`: a ~1 kHz sampling profiler of the render thread (split by
    frame phase: eye 0, eye 1, scope, overlays, the rest) and of DXVK's
    `dxvk-cs` / `dxvk-submit` / `dxvk-queue` threads, by module plus the
    hottest addresses. Every `perf_profile_seconds` (20).
  - `sps_probe`: every 30 s of play (six times), one frame's two eye passes
    are recorded draw by draw, matched, and every VS (c0-c95) / PS (c0-c31)
    register that differs between the eyes is reported, split into
    screen-sized and other targets; plus the frame's structure (render target
    segments, draws, how many were identical in both eyes) and every
    StretchRect (screen copies).
  *Tested (01:46 session): both work.*
  - Combat frame of about 28 ms: eye 0 about 8 ms, eye 1 about 7.5 ms,
    scope about 3.8 ms average, everything else about 8.5 ms.
  - dxvk-cs is 14-19% busy.
  - Per-eye registers: VS c2, c4-c14, PS c25.
  - No screen copies.
  - About half the draws near water go to the reflection and refraction.
  - Single-pass is worth about 7 ms (36 to 48 fps in combat).
  - Design and phases: `PERFORMANCE_PLAN.md`, "Single-pass design".
  - Set `perf_profile` / `sps_probe` back to 0 in the deployed cfg when
    measuring is done. The probe writes its report inside eye pass 1, and the
    logger opens, flushes and closes the file for every line, so a probe
    frame is slow by design.
- **Single-pass stereo, step 1 (2026-12-22):** `single_pass = 1`
  (template default 0), `single_pass_sky_scale` (16).
  *Tested once (03:19 session): clearly faster. The world, gun, HUD and water
  were right. The crosshair, fire, bullet holes and blood were wrong in the
  right eye. Fixed in ABI 2 (below).*
  *ABI 2 tested (04:02 session): everything correct in both eyes. Combat
  went from about 36 to 51 fps (28 to 19.6 ms). Eye 1's 7.4 ms engine pass
  is gone. Details in `PERFORMANCE_PLAN.md`, "Step 1 measured".*
  - The engine renders the left eye only. Our `d3d9.dll` records that pass
    and replays it for the right eye. Each vertex is moved into the right
    eye's view by a per-view correction in the vertex shader.
  - The correction is chosen per view-projection matrix:
    - main camera, viewmodel and anything else at the eye: eye-to-eye
      transform;
    - 3D skybox: the same at 1/16 scale;
    - HUD windows: sinvr predicts the right eye's window by running its own
      Ortho logic dry with the eye set to 1, and hands the pair over;
    - anything else: unchanged.
  - Draws into other targets (water reflection and refraction, monitors) are
    replayed as the left eye drew them. Reflections therefore look flat in the
    right eye.
  - ABI 2 (`SinVRStereoVersion` 2):
    - **Fixed-function draws are corrected too.** In the first test they were
      not: the crosshair (debug-overlay lines), decals and some sprites
      landed at the left eye's screen position in the right eye. They are
      classified from D3D's VIEW and PROJECTION. DXVK's fixed-function vertex
      shader applies the same correction. Screen-space (pre-transformed)
      vertices stay as they are.
    - **Camera-space particles** (`particlemgr.cpp` loads an identity VIEW
      and pre-transforms into view space) were taken for the skybox. That
      gave them 1/16 of the eye offset. A bare projection now takes the
      correction of the view it was drawn inside. A distant camera counts as
      skybox only if its rotation matches eye 0's.
    - Every 900 replays DXVK's log (`SinEpisodes_laa_d3d9.log`) lists every
      view, starting with "D3D9 stereo". Each line gives its kind, draws,
      fixed-function draws, camera and matrix.
  - Off in menus, without per-eye projection, and with an older `d3d9.dll`
    (it exports `SinVRStereoVersion`). If the `d3d9.dll` has to skip a replay,
    that frame's right eye is stale and a warning is logged. After three, it
    turns itself off for the run.
  - Heartbeat lines start with `single-pass:`. They give frames, replays,
    draws, how many views got each correction, and a check of the engine's
    view matrix against our model of it.
  - DXVK side: `dxvk-sinvr` only (`d3d9_stereo.h`, `D3D9DeviceEx::Stereo*`,
    `DxvkCsRecorder`, replay mode in `DxvkContext`, the dxbc-spirv SM3
    position fix-up). Not in `dxvk-patch/`.
  - The shader cache version changed (`+sinvr-sps1`), so the first run
    recompiles shaders and stutters for a while.
- **Material names cached** by material pointer in `Detour_Bind`, the top
  sinvr entry in the profile. Cleared on device reset and every 4000 frames.
  *Not tested yet.*
- Cheap water in the scope pass was skipped. sinvr can only change cvars
  through the engine's command queue: it applies next frame, to every pass.

- **Single-pass: refraction fixed in the replayed eye (steam, heat haze).** These
  shaders pass their clip-space position to the pixel shader to sample a copy of
  the frame. Only the position output was corrected, so the right eye sampled at
  left-eye coordinates and showed a shifted ghost of the scene. A texcoord output
  holding the position is now corrected too, in clip space or in the texture-space
  form `Refract_vs20` uses (`0.5·(x + w, w − y), w`) (`d3d9.dll`, shader cache
  version `sinvr-sps3`). The first try (clip space only) did not fix the steam. Radio caller placement *tested*. Refraction fix
  *untested*.

### Where we stopped (2026-12-21) and what is left

Stage 4 test results:
- Heal and death full-screen tints now fill the view: *tested*.
- Subtitles (size 2.6) and hints (size 1.3) are readable: *tested*.
- White-out fades are *untested*. They should go through the same
  screen-fade window (near plane -99999) that is now left untouched.
- Vanilla health/ammo HUD still splits into two when looking down over the
  gun, even with `hud_anchor_depth` 28. Low priority. Next things to try: a
  smaller depth; fading the HUD while it overlaps the gun; or drawing it only
  when the gun is lowered.

Still to do, in no fixed order:
- **Optimisation pass (high):** combat-heavy runs slowed down badly. Start
  from `..\STEREO_PERFORMANCE_GUIDE.md` (written in the Tomb Raider Legend
  session; reviewed 2026-12-22 in `PERFORMANCE_PLAN.md`). Profile first: frame-time heartbeat, the per-eye passes, draw-probe
  and HUD ImGui texture work per frame, and the panel-routing paint hook.
- HUD stage 7 (hardcore) built 2026-12-23. Stage 5 dropped, stage 6 built (radio caller).
- Roadmap after that: third-person mode, gamepad, main menu, three-point
  stock pin, legs and floor height.

### Controls
- **Key bindings reworked.** Alt fire is now gun-hand grip + trigger only.
  *Tested.*
- **Police radio:** double-click the off hand's grip, holding the second click.
  *Tested.*

### VR settings menu
- **In-headset settings menu** (double-click the move stick). Changes apply live
  and are saved to `sinvr.cfg`. Pages: Comfort, Controls, Weapons, Holsters,
  Body, Image, View, Menu. Built with Dear ImGui 1.91.8 (MIT). *Tested.*
- **Holster zone editor:** the position and size of each holster zone and the
  magazine pouch, with the zones shown while the Holsters page is open.
  *Tested.*
- Menu opacity, distance, size and height settings (`vr_menu_*`). *Tested.*

### Image
- **Image settings**, live on the Image page: brightness, contrast, gamma,
  saturation, contrast-adaptive sharpening and fake HDR. At the defaults the pass
  is skipped and costs nothing. Keys: `image_adjust`, `image_brightness`,
  `image_contrast`, `image_gamma`, `image_saturation`, `image_sharpen`,
  `image_fake_hdr`. *Tested.*
  Needs `d3dcompiler_47.dll` (part of Windows 10/11); without it the page does
  nothing and the log says why.

### View and launch
- **Forward follows you at launch:** the view recentres when the headset is put
  on and once when the first level starts, so a headset that was off your head or
  facing elsewhere at launch no longer sets the wrong forward. Keys:
  `recenter_on_headset_on`, `recenter_on_first_level`. *Tested.*
- **Launcher closes with the game.** `sinvr_launcher.exe` now waits for the game
  and closes when it quits. On a failure it still waits for Enter, so the error
  can be read. *Tested.*

### Release checklist for this build (done for 2.0.0)
- Ship `openxr_loader.dll`, add it to `uninstall_sinvr.bat` (DLL list and text), and add
  the OpenXR SDK (Apache-2.0) to THIRD-PARTY-NOTICES.txt.
- Add **Dear ImGui (MIT)** to `THIRD-PARTY-NOTICES` (`NOTICE` already has it).
- Ship the `blade_vr` generator, never `blade_vr.mdl` or any FBX data.
- Ship `sinvr_menu/platform.mesh` and `platform.tex` beside `sinvr.dll` (run
  `tools/make_menu_platform.py`); the uninstaller must remove the folder.
- Ship `sinvr_hud/*.rgba` beside `sinvr.dll` (run `tools/make_hud_textures.py`
  first). The art is the user's own; confirm they want it in the release.
- Run the release name scrub (ASCII and UTF-16; `d3d9.dll` RSDS strip and
  assert-path rewrite).
- Check that the new cfg keys above are in the shipped template (they are in
  `src/common/config.h`).
