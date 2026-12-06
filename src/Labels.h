#pragma once
#include <cstdint>

namespace labels {

// Called when a nametag carries the typing marker {FAFA02}; x,y,z is the label's world position.
using TypingFn = void (*)(float x, float y, float z);

// Hooks samp's 3D-label text draw. Must run after samp.dll is unpacked (one attempt only).
//   {FAFA01} in a nametag -> hourglass (AFK) glyph drawn with samp's own icon font
//   {FAFA02} in a nametag -> onTyping(pos) so chabar draws its own typing bubble
void Install(uintptr_t sampBase, void (*log)(const char* line), TypingFn onTyping);
void SetHideTyping(bool hide);
void Uninstall();

}
