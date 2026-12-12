#pragma once

namespace carve::test
{

// Every kernel ported to carve-core (kernels/plugin/RustPort.h), played by
// its C++ original and by the Rust port through the same input and the same
// parameter moves, compared sample for sample. They must be the same to the
// bit: the app plays the port where it links carve-core and the C++
// elsewhere, and the web playground plays the port. Prints a line per type;
// returns the number that differ. Without carve-core in the build there is
// nothing to compare, and it says so.
// Run by carve-render --check-rust-ports.
int runRustPortChecks();

}
