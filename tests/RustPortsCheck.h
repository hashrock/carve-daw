#pragma once

namespace carve::test
{

// Every kernel ported to carve-core (kernels/plugin/RustPort.h), played by
// its C++ original and by the Rust port through the same input and the same
// parameter moves, compared sample for sample. They must be the same to the
// bit: the C++ is the reference the port was made from, and the app and the
// web playground play the port. Prints a line per type; returns the number
// that differ.
// Run by carve-render --check-rust-ports.
int runRustPortChecks();

}
