// Keyboard layout: SDL scancodes <-> PS/2 set 1 scancodes <-> virtual keys, and the key names
// GetKeyNameText reports. One US keyboard, as the game's own scancode tables assume a fixed layout.
#include "user32_internal.h"

namespace bw1::user32
{
namespace
{
#define K(sdl, set1, ext, vk, name) {SDL_SCANCODE_##sdl, set1, ext, vk, name}

const KeyInfo kKeys[] = {
	K(ESCAPE, 0x01, false, 0x1B, "Esc"),
	K(1, 0x02, false, '1', "1"),
	K(2, 0x03, false, '2', "2"),
	K(3, 0x04, false, '3', "3"),
	K(4, 0x05, false, '4', "4"),
	K(5, 0x06, false, '5', "5"),
	K(6, 0x07, false, '6', "6"),
	K(7, 0x08, false, '7', "7"),
	K(8, 0x09, false, '8', "8"),
	K(9, 0x0A, false, '9', "9"),
	K(0, 0x0B, false, '0', "0"),
	K(MINUS, 0x0C, false, 0xBD, "-"),
	K(EQUALS, 0x0D, false, 0xBB, "="),
	K(BACKSPACE, 0x0E, false, 0x08, "Backspace"),
	K(TAB, 0x0F, false, 0x09, "Tab"),
	K(Q, 0x10, false, 'Q', "Q"),
	K(W, 0x11, false, 'W', "W"),
	K(E, 0x12, false, 'E', "E"),
	K(R, 0x13, false, 'R', "R"),
	K(T, 0x14, false, 'T', "T"),
	K(Y, 0x15, false, 'Y', "Y"),
	K(U, 0x16, false, 'U', "U"),
	K(I, 0x17, false, 'I', "I"),
	K(O, 0x18, false, 'O', "O"),
	K(P, 0x19, false, 'P', "P"),
	K(LEFTBRACKET, 0x1A, false, 0xDB, "["),
	K(RIGHTBRACKET, 0x1B, false, 0xDD, "]"),
	K(RETURN, 0x1C, false, 0x0D, "Enter"),
	K(LCTRL, 0x1D, false, 0xA2, "Ctrl"),
	K(A, 0x1E, false, 'A', "A"),
	K(S, 0x1F, false, 'S', "S"),
	K(D, 0x20, false, 'D', "D"),
	K(F, 0x21, false, 'F', "F"),
	K(G, 0x22, false, 'G', "G"),
	K(H, 0x23, false, 'H', "H"),
	K(J, 0x24, false, 'J', "J"),
	K(K, 0x25, false, 'K', "K"),
	K(L, 0x26, false, 'L', "L"),
	K(SEMICOLON, 0x27, false, 0xBA, ";"),
	K(APOSTROPHE, 0x28, false, 0xDE, "'"),
	K(GRAVE, 0x29, false, 0xC0, "`"),
	K(LSHIFT, 0x2A, false, 0xA0, "Shift"),
	K(BACKSLASH, 0x2B, false, 0xDC, "\\"),
	K(Z, 0x2C, false, 'Z', "Z"),
	K(X, 0x2D, false, 'X', "X"),
	K(C, 0x2E, false, 'C', "C"),
	K(V, 0x2F, false, 'V', "V"),
	K(B, 0x30, false, 'B', "B"),
	K(N, 0x31, false, 'N', "N"),
	K(M, 0x32, false, 'M', "M"),
	K(COMMA, 0x33, false, 0xBC, ","),
	K(PERIOD, 0x34, false, 0xBE, "."),
	K(SLASH, 0x35, false, 0xBF, "/"),
	K(RSHIFT, 0x36, false, 0xA1, "Right Shift"),
	K(KP_MULTIPLY, 0x37, false, 0x6A, "Num *"),
	K(LALT, 0x38, false, 0xA4, "Alt"),
	K(SPACE, 0x39, false, 0x20, "Space"),
	K(CAPSLOCK, 0x3A, false, 0x14, "Caps Lock"),
	K(F1, 0x3B, false, 0x70, "F1"),
	K(F2, 0x3C, false, 0x71, "F2"),
	K(F3, 0x3D, false, 0x72, "F3"),
	K(F4, 0x3E, false, 0x73, "F4"),
	K(F5, 0x3F, false, 0x74, "F5"),
	K(F6, 0x40, false, 0x75, "F6"),
	K(F7, 0x41, false, 0x76, "F7"),
	K(F8, 0x42, false, 0x77, "F8"),
	K(F9, 0x43, false, 0x78, "F9"),
	K(F10, 0x44, false, 0x79, "F10"),
	K(PAUSE, 0x45, false, 0x13, "Pause"),
	K(NUMLOCKCLEAR, 0x45, true, 0x90, "Num Lock"),
	K(SCROLLLOCK, 0x46, false, 0x91, "Scroll Lock"),
	K(KP_7, 0x47, false, 0x67, "Num 7"),
	K(KP_8, 0x48, false, 0x68, "Num 8"),
	K(KP_9, 0x49, false, 0x69, "Num 9"),
	K(KP_MINUS, 0x4A, false, 0x6D, "Num -"),
	K(KP_4, 0x4B, false, 0x64, "Num 4"),
	K(KP_5, 0x4C, false, 0x65, "Num 5"),
	K(KP_6, 0x4D, false, 0x66, "Num 6"),
	K(KP_PLUS, 0x4E, false, 0x6B, "Num +"),
	K(KP_1, 0x4F, false, 0x61, "Num 1"),
	K(KP_2, 0x50, false, 0x62, "Num 2"),
	K(KP_3, 0x51, false, 0x63, "Num 3"),
	K(KP_0, 0x52, false, 0x60, "Num 0"),
	K(KP_PERIOD, 0x53, false, 0x6E, "Num Del"),
	K(NONUSBACKSLASH, 0x56, false, 0xE2, "\\"),
	K(F11, 0x57, false, 0x7A, "F11"),
	K(F12, 0x58, false, 0x7B, "F12"),
	K(KP_ENTER, 0x1C, true, 0x0D, "Num Enter"),
	K(RCTRL, 0x1D, true, 0xA3, "Right Ctrl"),
	K(KP_DIVIDE, 0x35, true, 0x6F, "Num /"),
	K(PRINTSCREEN, 0x37, true, 0x2C, "Prnt Scrn"),
	K(RALT, 0x38, true, 0xA5, "Right Alt"),
	K(HOME, 0x47, true, 0x24, "Home"),
	K(UP, 0x48, true, 0x26, "Up"),
	K(PAGEUP, 0x49, true, 0x21, "Page Up"),
	K(LEFT, 0x4B, true, 0x25, "Left"),
	K(RIGHT, 0x4D, true, 0x27, "Right"),
	K(END, 0x4F, true, 0x23, "End"),
	K(DOWN, 0x50, true, 0x28, "Down"),
	K(PAGEDOWN, 0x51, true, 0x22, "Page Down"),
	K(INSERT, 0x52, true, 0x2D, "Insert"),
	K(DELETE, 0x53, true, 0x2E, "Delete"),
	K(LGUI, 0x5B, true, 0x5B, "Left Windows"),
	K(RGUI, 0x5C, true, 0x5C, "Right Windows"),
	K(APPLICATION, 0x5D, true, 0x5D, "Application"),
};
#undef K
} // namespace

const KeyInfo* KeyFromScancode(SDL_Scancode scancode)
{
	for (const KeyInfo& key : kKeys)
		if (key.scancode == scancode)
			return &key;
	return nullptr;
}

const KeyInfo* KeyFromSet1(uint8_t set1, bool extended)
{
	for (const KeyInfo& key : kKeys)
		if (key.set1 == set1 && key.extended == extended)
			return &key;
	return nullptr;
}

const KeyInfo* KeyFromVK(int vk)
{
	for (const KeyInfo& key : kKeys)
		if (key.vk == vk)
			return &key;
	return nullptr;
}
} // namespace bw1::user32
