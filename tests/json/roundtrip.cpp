// Json::dump must round-trip every finite binary64 value: a descriptor hashed
// from in-memory numbers is otherwise unreproducible after a dump/parse cycle.
// Run as: pv_json_roundtrip_test
#include "json.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(e) do { if (!(e)) { std::printf("FAIL %s (line %d)\n", #e, __LINE__); ++failures; } } while (false)

int main() {
    const std::vector<double> values = {
        0.0, -0.0, 1.0, -1.0, 0.5, 125.19999694824219, 0.1 + 0.2, 1.0 / 3.0,
        1e-7, 1e-6, 1e20, 1e21, 1e22, 9007199254740991.0, 9007199254740993.0,
        1.7976931348623157e308, 5e-324, 123456789.123456789, -2.2250738585072014e-308,
    };
    for (double value : values) {
        Json j(value);
        const std::string text = j.dump(-1);
        const Json back = Json::parse(text);
        CHECK(back.num() == value && "value round trip");
        std::string canonical;
        CHECK(j.canonicalize(canonical));
        const Json canonBack = Json::parse(canonical);
        CHECK(canonBack.num() == value && "canonical round trip");

        // Nested: a float-derived coordinate inside a descriptor-like object.
        Json obj = Json::object();
        Json pins = Json::array();
        Json pin = Json::object();
        pin.set("id", "pin0");
        Json at = Json::array();
        at.push(value);
        at.push(-value);
        pin.set("breadboard", at);
        pins.push(pin);
        obj.set("part", Json::object());
        obj.findMember("part")->set("pins", pins);
        const Json reparsed = Json::parse(obj.dump(-1));
        CHECK(reparsed["part"]["pins"][size_t{0}]["breadboard"][size_t{0}].num() == value);
    }
    // Integer-looking values keep their plain form, not an exponent.
    CHECK(Json(1024.0).dump(-1) == "1024");
    if (failures) std::printf("FAILED: %d\n", failures);
    else std::printf("PASS: json dump round-trips %zu finite doubles\n", values.size());
    return failures ? 1 : 0;
}
