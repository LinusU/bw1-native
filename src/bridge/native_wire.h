// BW1 native bridge v1. Little endian, sizeof(float) == 4, no host pointers.
// A Unix stream inherited as BW1_BRIDGE_FD. Each Step + input_count Events
// requests exactly one Present + payload. Quit has no reply.
#pragma once
#include <stdint.h>
namespace bw1::wire {
#pragma pack(push,4)
struct Step {
    uint32_t magic; // 0x31515742
    uint32_t flags; // 1 request RGBA, 2 quit, 4 drive camera, 8 enable link
    uint32_t input_count, sample;
    float eye[3], focus[3];
};
struct Event {
    uint32_t kind; // 1 move, 2 relative, 3 button, 4 wheel, 5 key, 6 focus
    int32_t a,b,c,d; // As in BW1FRAMES1. key = vk,scan,extended,down
};
// All transforms in original game space. IDs must be stable for the lifetime
// of their objects. Use mesh_key consistently across entities, poses and aliases.
struct Entity {
    uint32_t id, serial;
    int32_t mesh; // pack index, or -1
    uint32_t mesh_key, object_type, flags; // flags: 1 morph, 2 has colour
    float matrix[12], sink, cut; // cut defaults to 1
    uint32_t colour; // ARGB
};
struct Mist {
    uint32_t id;
    float position[3], radius, height, color[4];
};
struct Bones {
    uint32_t id; // 0 for hand
    int32_t mesh;
    uint32_t mesh_key, count; // immediately followed by count * float[12] world matrices
};
struct Alias {
    uint32_t mesh_key, bytes; // immediately followed by bytes of Mesh::signature() UTF8, no NUL
};
struct Line { uint16_t text[256]; uint32_t color; float size; };
struct Prompt {
    uint16_t text[128];
    float x,y;
    uint32_t flags, mode, button, mouse, icon, color, tint, left;
};
struct Ring { float centre[3], radius; uint32_t color; };
struct Present {
    uint32_t magic; // 0x31505742
    uint32_t flags; // 1 RGBA follows, 2 in game, 4 link valid, 8 hand placement valid
    uint64_t frame;
    double virtual_s;
    uint32_t width, height, entity_count, mist_count, pose_count, alias_count;
    uint32_t line_count, prompt_count, ring_count, glow_count;
    char land[128]; // basename or game path, NUL terminated
    float eye[3], focus[3], fov, near_plane; // horizontal radians
    float hour, night, dusk_start, dusk_end, day, moon, sky_tint[3], light_tint[3];
    uint64_t cursor_sets;
    int32_t cursor_x, cursor_y;
    uint64_t link_serial, link_frame;
    float from_eye[3], from_focus[3], wanted_eye[3], wanted_focus[3];
    uint32_t drivable, applied, features, hand, buttons;
    float hand_at[3], distance, lift, mouse[2]; // mouse normalized 0..1
    uint32_t hand_state, held;
    float bars;
    int32_t text_box[4];
};
// Payload order: Alias[], Entity[], Mist[], Bones[], Line[], Prompt[], Ring[],
// float[3] glows[], and if flags&1 then width*height*4 top-down RGBA8 bytes.
#pragma pack(pop)
} // namespace bw1::wire
