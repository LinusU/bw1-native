// The frame protocol between bw1-native and its Unreal renderer, version 2.
// The same file is in both repositories: bw1-native/src/bridge/native_wire.h and
// unreal-bw1/game/native_wire.h.
//
// The two processes share a connected Unix stream, which the game inherits as
// BW1_BRIDGE_FD. They run in lockstep: one Step (and its events) lets the game run
// until it next presents a frame, and that frame comes back as one Present (and its
// payload). The game's clock moves only by the steps' dt, so a frame shows exactly the
// moment that Unreal draws it for, with the input that Unreal had by then.
//
// The scene is retained: a Present carries the entities that are new or differ from what
// was last sent, and the ids of those that are gone. Poses are sent in full for every
// frame. Little endian, no host pointers. Everything is in the game's own space (metres,
// Y up); a matrix is three rows of axes, then the origin.
#pragma once

#include <stdint.h>

namespace bw1::wire
{
#pragma pack(push, 4)

constexpr uint32_t kStepMagic = 0x32515742;    // "BWQ2"
constexpr uint32_t kPresentMagic = 0x32505742; // "BWP2"

enum StepFlags : uint32_t
{
	kStepPicture = 1, // Draw the game's own picture as well, and send it.
	kStepQuit = 2,    // Close the game. There is no reply.
	kStepGestures = 4, // Append what the Gesture records are for.
	kStepTricons = 8,  // Append the Tricon records.
	kStepShapes = 16,  // Append the Shape records.
	kStepStrands = 32, // Append the Strand records.
	kStepOverlay = 64, // Append the Plate and Label records.
	kStepEffects = 128, // Append the FxTexture, Quad and Rain records, and the gloom.
	kStepBalloons = 512, // Append the Balloon records.
	kStepArenas = 4096,  // Append the Arena records.
	kStepFootprints = 8192, // Append the Footprint records.
};

struct Step
{
	uint32_t magic;
	uint32_t flags;
	uint32_t event_count;
	uint32_t reserved;
	double   dt; // How far the game's clock moves for this frame, in seconds.
};

enum EventKind : uint32_t
{
	kEventMove = 1,     // a, b: the cursor's place in the game's picture, in its pixels.
	kEventRelative = 2, // a, b: how far the mouse itself moved, in its pixels.
	kEventButton = 3,   // a: 0 left, 1 right, 2 middle. b: down.
	kEventWheel = 4,    // a: in units of 120 for each notch.
	kEventKey = 5,      // a: virtual key. b: scan code. c: extended. d: down.
	kEventFocus = 6,    // a: the window has the focus.
};

struct Event
{
	uint32_t kind;
	int32_t  a, b, c, d;
};

enum EntityFlags : uint32_t
{
	kEntityMorph = 1,  // Draped over the land.
	kEntityColour = 2, // Drawn in `colour`, and see-through by its alpha.
	kEntityPosed = 4,  // Drawn by its Bones: only in the frames that have some for it.
	kEntityOnLand = 8, // The land under it shows the footprint of its mesh, if that has one.
	kEntityCrop = 16,  // A field: `colour` is what the game tints its crop by, and `cut` 0 that it has none.
};

struct Entity
{
	uint32_t id;          // Of this object for as long as it exists. Never 0.
	int32_t  mesh;        // Index in AllMeshes.g3d, or -1 for a mesh known by its key only.
	uint32_t mesh_key;    // Names a mesh within this session. See Alias.
	uint32_t object_type; // OBJECT_TYPE, or ~0.
	uint32_t flags;
	uint32_t owner; // The entity this is a part of (an eye's body), or 0.
	float    matrix[12];
	float    sink;   // Lowered by this (negative) fraction of its mesh's height.
	float    cut;    // How much of its height is built, 0 to 1.
	uint32_t colour; // ARGB
};

enum : uint32_t
{
	kHandId = 0xb0000000,    // The player's hand.
	kAdvisorId = 0xc0000000, // The two advisors, + 0 and + 1.
};

enum BonesFlags : uint32_t
{
	kBonesOverlay = 1, // Drawn over the world, close to the camera (the advisors).
};

struct Bones
{
	uint32_t id; // Of an entity, or one of the above, which have no entity.
	int32_t  mesh;
	uint32_t mesh_key;
	uint32_t flags;
	uint32_t count; // Followed by count * float[12], each from its bone's space to the world.
};

// Follows the first use of a mesh that is not in AllMeshes.g3d.
struct Alias
{
	uint32_t mesh_key;
	uint32_t bytes; // Followed by this many of its bw1_formats::Mesh::signature(), without a NUL.
	                // A creature or the hand has the name of its base file instead, as in
	                // CreatureMesh_C_Sheep_Base, and a key of its own.
};

struct Mist
{
	uint32_t id;
	float    position[3], radius, height, color[4];
};

struct Line
{
	uint16_t text[256];
	uint32_t color; // ARGB
	float    size;
	float    x, y;  // The top left of the line, in pixels of the game's picture.
};

struct Prompt
{
	uint16_t text[128];
	float    x, y;
	uint32_t flags, mode, button, mouse, icon, color, tint, left;
};

struct Ring
{
	float    centre[3], radius;
	uint32_t color;
};

struct Glow
{
	float at[3];
};

// A gesture that the player can make now. The game shows them in the bottom right corner while no
// text is on the screen: the shape, a dot that runs along it, and above it what it is for. The places
// and sizes are in pixels of the game's picture.
struct Gesture
{
	uint32_t type;       // GESTURE_TYPE. The shape is cell type % 16, four in a row, of
	                     // data\textures\S_Gesture<type / 16>.raw, blended by its alpha.
	int32_t  leash;      // The LEASH_TYPE (1 to 3) whose collar turns above it, or -1.
	int32_t  spell;      // Else the SPELL_SEED_TYPE of the seed there, or -1.
	uint32_t colour;     // ARGB of the shape: the player's, faded with all the gestures.
	float    shape[3];   // Its centre and half its width.
	float    dots[2][4]; // Of up to two: the centre, half the width and the brightness, 0 for none.
	                     // Added to the picture, white: frame 40, eight in a row, of
	                     // data\textures\S_SpriteSheet2.raw.
	float    above[3];   // The centre of the collar or seed, and the pixels for a unit of its mesh.
};

// A symbol at the hand that says what the camera is doing: moving, zooming, tilting or turning.
struct Tricon
{
	uint32_t frame;          // Of the sheet data\textures\atmos.raw, from the top left,
	uint32_t frames_per_row; // with so many in a row.
	float    x, y, size;     // Its middle and how wide it is, in pixels of the game's picture.
	float    angle;          // As the game's sprite has it, in radians.
	uint32_t colour;         // ARGB
};

// How the game has mixed a creature or the player's hand out of its files: when it is first
// used, and whenever that changes.
struct Shape
{
	uint32_t mesh_key;    // Of the mesh its Bones name.
	float    evil_good;   // -1 is all evil, thin or weak; 1 is all good, fat or strong.
	float    thin_fat;
	float    weak_strong;
	uint32_t skin_count;  // Followed by as many Skin.
};

// What its body looks like by now: tattoos, bruises and cuts are painted in.
struct Skin
{
	uint32_t id;            // Of the skin, in the file of the mesh.
	uint32_t width, height; // Followed by width * height * 4 bytes of RGBA8, from the top down.
};

// A strip turned to the camera: a hair of a creature, or the rope of its leash.
struct Strand
{
	uint32_t texture;     // 0: data\c_ape_hair.raw, cut out at alpha 50; 1: data\textures\leash.raw.
	float    half_width;  // In metres.
	float    v0, v1;      // Across it.
	float    u_per_metre; // Along it, or 0 for 0 to 1 over the whole of it.
	uint32_t point_count; // Followed by as many StrandPoint.
};
struct StrandPoint
{
	float    position[3]; // In the world.
	uint32_t colour;      // ARGB
};

// What else the game writes on the screen in play: how the creature is, that the game is paused,
// timers. The plates are behind the labels.
struct Plate
{
	float    from[2], to[2]; // In pixels of the game's picture.
	uint32_t colour;         // ARGB
	uint32_t frame;          // 1: only its outline.
};
struct Label
{
	uint16_t text[64];
	float    x, y, size; // In pixels of the game's picture; y is its top.
	uint32_t colour;     // ARGB
	uint32_t align;      // 0: x is its left end, 1: its right end, 2: its middle.
	uint32_t style;      // 1: its letters turn, one after the other (HelpText::DrawPauseText).
};

// What the game's effects are made of: the sprites of its particles and lights, and the triangles of
// its ribbons. In the order in which the game draws them, which is from the far to the near.
struct FxTexture
{
	char name[64]; // Of a .raw file of the game, as it names it, NUL terminated.
};
enum QuadFlags : uint32_t
{
	kQuadAdded = 1, // Its colour is added to the picture, as much as its alpha says. Else it covers.
	kQuadOnTop = 2, // Also over what is nearer.
};
// Two triangles, of the corners 0 1 2 and 1 3 2. A triangle alone has its last corner twice.
struct Quad
{
	float    corner[4][3]; // In the world.
	float    uv[4][2];
	uint32_t colour[4]; // ARGB, which the texture is multiplied by.
	uint32_t specular;  // RGB, which is added to that.
	uint32_t texture;   // Index of this frame's FxTexture, or ~0 for none.
	uint32_t flags;     // QuadFlags.
};

// Rain that falls on a square of 160 m, as the game draws it: 128 strokes from the ground to the clouds.
struct Rain
{
	float centre[3]; // On the ground.
	float alpha;     // How much a stroke covers at its foot, 0 to 1, before the fading with distance.
	float height;    // Of the clouds that it comes from.
};

// The edge of an arena where two creatures are fighting: a sheet of light that stands on the land in
// a circle, as GArena::Draw shows it. Its height waves, three times around the circle.
struct Arena
{
	float    centre[3], radius; // In metres.
	float    strength;          // 0 to 1.
	uint32_t colour;            // RGB
	float    phase;             // Of the waves: they are at cos(3 angle - 3 phase), angle from +x towards +z.
};

// A rounded box behind some of the labels, which can have the tail of a speech bubble. The plates
// are over it. With a tail it has square upper corners.
struct Balloon
{
	float    from[2], to[2]; // In pixels of the game's picture.
	float    corner;         // The radius of its corners, and the size of the tail's square.
	float    tail[2];        // The upper left of the tail's square.
	uint32_t colour;         // ARGB, at the bottom. The outline is black.
	uint32_t upper;          // The alpha at the top, 0 to 255.
	uint32_t side;           // 0: no tail, 1: its tip is at the lower left, 2: at the lower right.
	uint32_t more;           // Arrows for the text that can be scrolled to. 1: upwards, 2: downwards.
};

// The footprint of a mesh on the land, such as trodden earth or furrows, where nothing else stands.
struct Footprint
{
	int32_t  mesh;     // As those of an Entity.
	uint32_t mesh_key;
	uint32_t brook;    // It has no colour of its own: water runs where its picture is see-through.
	float    matrix[12];
};

enum PresentFlags : uint32_t
{
	kPresentPicture = 1, // The game's picture follows.
	kPresentInGame = 2,  // A land is loaded.
	kPresentReset = 4,   // Forget all entities sent before this frame.
	// Something is on screen that only the game's own picture shows: no land is loaded, or
	// there is a film, a menu, a dialog, a room of the temple or a fade. Set with or without
	// kStepPicture. Not for subtitles, prompts, the cinematic bars or the hand.
	kPresentPictureOnly = 8,
	kPresentGestures = 16, // Gesture records follow, because of kStepGestures.
	kPresentTricons = 32,  // Tricon records follow, because of kStepTricons.
	kPresentShapes = 64,   // Shape records follow, because of kStepShapes.
	kPresentStrands = 128, // Strand records follow, because of kStepStrands.
	kPresentOverlay = 256, // Plate and Label records follow, because of kStepOverlay.
	kPresentEffects = 512, // FxTexture, Quad and Rain records follow, and the gloom, because of kStepEffects.
	kPresentBalloons = 2048, // Balloon records follow, because of kStepBalloons.
	kPresentArenas = 8192,   // Arena records follow, because of kStepArenas.
	kPresentFootprints = 16384, // Footprint records follow, because of kStepFootprints.
};

struct Present
{
	uint32_t magic;
	uint32_t flags;
	uint64_t frame;
	double   clock; // The game's clock, in seconds.
	uint32_t width, height; // Of the game's picture, which the cursor and the text use.

	uint32_t alias_count, entity_count, removed_count, bones_count;
	uint32_t mist_count, line_count, prompt_count, ring_count, glow_count;

	char  land[128]; // Its script or file, NUL terminated.
	float eye[3], focus[3];
	float fov; // Across the picture, in radians.
	float near_plane;

	float hour, night, dusk_start, dusk_end, day, moon, sky_tint[3], light_tint[3];

	uint64_t cursor_sets; // How many times the game has put the cursor somewhere itself,
	int32_t  cursor_x, cursor_y; // and where it is now.

	float   bars; // The cinematic bars, 0 to 1.
	int32_t text_box[4];
};

// Payload order: Alias[], Entity[], uint32_t removed ids[], Bones[], Mist[], Line[],
// Prompt[], Ring[], Glow[], and with kPresentPicture width * height * 4 bytes of RGBA8,
// from the top down. Then with kPresentGestures a uint32_t count and as many Gesture, and
// with kPresentTricons a uint32_t count and as many Tricon, with kPresentShapes a
// uint32_t count and as many Shape, with kPresentStrands a uint32_t count and as many Strand,
// with kPresentOverlay a uint32_t count and as many Plate, and the same of Label, and with
// kPresentEffects a uint32_t count and as many FxTexture, the same of Quad and of Rain, and then
// a float: how much the weather darkens what the camera looks at, 0 to 1. Last, with
// kPresentBalloons a uint32_t count and as many Balloon, with kPresentArenas the same of Arena,
// and with kPresentFootprints the same of Footprint.

#pragma pack(pop)

static_assert(sizeof(Step) == 24 && sizeof(Event) == 20 && sizeof(Entity) == 84);
static_assert(sizeof(Bones) == 20 && sizeof(Alias) == 8 && sizeof(Mist) == 40);
static_assert(sizeof(Line) == 528 && sizeof(Prompt) == 296 && sizeof(Ring) == 20 && sizeof(Glow) == 12);
static_assert(sizeof(Gesture) == 72 && sizeof(Tricon) == 28);
static_assert(sizeof(Shape) == 20 && sizeof(Skin) == 12);
static_assert(sizeof(Strand) == 24 && sizeof(StrandPoint) == 16);
static_assert(sizeof(Plate) == 24 && sizeof(Label) == 152 && sizeof(Balloon) == 44);
static_assert(sizeof(Footprint) == 60);
static_assert(sizeof(FxTexture) == 64 && sizeof(Quad) == 108 && sizeof(Rain) == 20);
static_assert(sizeof(Arena) == 28);
static_assert(sizeof(Present) == 312);
} // namespace bw1::wire
