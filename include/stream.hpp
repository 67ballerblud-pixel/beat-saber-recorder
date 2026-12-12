#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

// Tiny built-in web server that shows the recorder camera live in a browser (MJPEG).
// Open the page on a PC on the same Wi-Fi and share that browser window in Discord.
// Thread-safe. Nothing here touches Unity.
namespace Stream {
// Starts listening on the port (0.0.0.0). Safe to call again. Returns false if the port is taken.
bool Start(int port);
void Stop();
bool Running();
// True while at least one browser is connected, so the game can skip rendering when nobody watches.
bool HasClients();
// Publishes a new JPEG frame to every connected browser (copied; the caller keeps ownership).
void PushJpeg(const uint8_t* data, size_t size);
// "http://<quest ip>:<port>/" for display in the settings menu ("" if no network address was found).
std::string Url();
}  // namespace Stream
