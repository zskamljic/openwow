#pragma once

namespace owhook {

// Verifies that the host process is the exact 3.3.5a (12340) Wow.exe we have
// symbols for, by hashing its in-memory .text section (identical for the LAA-patched
// and unpatched executables). Must run before any detour is enabled.
bool verifyHostModule();

} // namespace owhook
