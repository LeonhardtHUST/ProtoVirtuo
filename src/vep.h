// Virtual electrical ports. A boundary is immutable for one communication
// window. Only the transient solver consumes it; never persist it in a design.
#pragma once
#include <array>
#include <map>

namespace pv::vep {

enum class Mode { Observe, Source, Line, TwoPort };

struct Boundary {
    Mode mode = Mode::Observe;
    double resistance = 0;
    double voltage = 0;  // E (source) or incident wave a (line), volts
    std::array<double, 4> y{};  // row-major admittance matrix, siemens
};

using Window = std::map<int, Boundary>;

struct Reading {
    double v = 0, i = 0;  // positive current flows into the port
    double v2 = 0, i2 = 0;
    double outgoing = 0;
};

}  // namespace pv::vep
