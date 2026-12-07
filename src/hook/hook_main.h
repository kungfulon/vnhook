#pragma once

namespace vnhook {

// Installs the hooks and serves events forever. Called on a dedicated thread
// by the platform entry point (dllmain.cpp).
void hook_main();

} // namespace vnhook
