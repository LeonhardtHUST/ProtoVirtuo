// Standalone parser test: a synthetic .fzpz (zip + .fzp XML + SVG artwork) has to
// come back as connectors plus app vector primitives, including a MESH fill.
//
// No SDL, no document model: this only exercises src/fritzing.cpp.
#include "fritzing.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::string(#expr) + " at line " + std::to_string(__LINE__)); } while (false)

namespace {

uint32_t crc32(const std::string& data) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        ready = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (unsigned char ch : data) c = table[(c ^ ch) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

void put16(std::string& out, uint32_t v) { out.push_back((char)(v & 0xFF)); out.push_back((char)((v >> 8) & 0xFF)); }
void put32(std::string& out, uint32_t v) {
    for (int i = 0; i < 4; i++) out.push_back((char)((v >> (8 * i)) & 0xFF));
}

// A zip with stored (uncompressed) members - enough for the parser, and no deflate
// writer is needed in the test.
std::string makeZip(const std::map<std::string, std::string>& files) {
    std::string out, central;
    std::vector<uint32_t> offsets;
    for (const auto& [name, body] : files) {
        offsets.push_back((uint32_t)out.size());
        put32(out, 0x04034b50u);
        put16(out, 20); put16(out, 0); put16(out, 0); put16(out, 0); put16(out, 0);
        put32(out, crc32(body));
        put32(out, (uint32_t)body.size());
        put32(out, (uint32_t)body.size());
        put16(out, (uint32_t)name.size()); put16(out, 0);
        out += name;
        out += body;
    }
    size_t i = 0;
    for (const auto& [name, body] : files) {
        put32(central, 0x02014b50u);
        put16(central, 20); put16(central, 20); put16(central, 0); put16(central, 0); put16(central, 0); put16(central, 0);
        put32(central, crc32(body));
        put32(central, (uint32_t)body.size());
        put32(central, (uint32_t)body.size());
        put16(central, (uint32_t)name.size()); put16(central, 0); put16(central, 0);
        put16(central, 0); put16(central, 0); put32(central, 0);
        put32(central, offsets[i++]);
        central += name;
    }
    std::string all = out + central;
    put32(all, 0x06054b50u);
    put16(all, 0); put16(all, 0);
    put16(all, (uint32_t)files.size()); put16(all, (uint32_t)files.size());
    put32(all, (uint32_t)central.size());
    put32(all, (uint32_t)out.size());
    put16(all, 0);
    return all;
}

std::string fzpXml() {
    return R"XML(<?xml version="1.0" encoding="UTF-8"?>
<module moduleId="demo.part" fritzingVersion="1.0.0">
  <title>Demo Part</title>
  <author>Test Author</author>
  <label>U</label>
  <description>&lt;p&gt;A demo&lt;/p&gt;</description>
  <views>
    <breadboardView>
      <layers image="breadboard/demo.svg"/>
    </breadboardView>
  </views>
  <connectors>
    <connector id="c1" name="P1">
      <views><breadboardView><p svgId="conn1" layer="breadboard"/></breadboardView></views>
    </connector>
    <connector id="c2" name="P2">
      <views><breadboardView><p svgId="conn2" layer="breadboard"/></breadboardView></views>
    </connector>
  </connectors>
  <buses><bus id="b1"><nodeMember connectorId="c1"/><nodeMember connectorId="c2"/></bus></buses>
</module>
)XML";
}

std::string svgArtwork() {
    return R"SVG(<?xml version="1.0" encoding="UTF-8"?>
<svg xmlns="http://www.w3.org/2000/svg" width="200" height="100" viewBox="0 0 200 100">
  <g transform="translate(5,5)">
    <rect id="conn1" x="10" y="10" width="20" height="20" fill="#ff0000"/>
    <rect id="conn2" x="60" y="10" width="20" height="20" fill="#00ff00"/>
    <path d="M0 0 L100 0 L100 50 Z" fill="#0000ff"/>
  </g>
</svg>
)SVG";
}

std::map<std::string, std::string> partFiles() {
    return {{"part.fzp", fzpXml()}, {"svg.breadboard.demo.svg", svgArtwork()}};
}

std::string writeTemp(const std::string& data, const char* suffix) {
    std::random_device rd;
    auto path = std::filesystem::temp_directory_path() /
                ("pv-fritzing-" + std::to_string(rd()) + suffix);
    std::ofstream out(path, std::ios::binary);
    CHECK(out.good());
    out.write(data.data(), (std::streamsize)data.size());
    return path.string();
}

int meshCount(const FzPart& fz) {
    int n = 0;
    for (const auto& p : fz.bbGfx)
        if (p.kind == Prim::MESH) {
            n++;
            CHECK(p.pts.size() >= 3 && p.pts.size() % 3 == 0);
            CHECK((p.fill & 0xFF) != 0);
        }
    return n;
}

}  // namespace

int main() try {
    // 1. parse straight from members
    FzPart fz;
    std::string err;
    CHECK(parseFritzingPart(partFiles(), fz, &err));
    CHECK(fz.moduleId == "demo.part" && fz.title == "Demo Part" && fz.author == "Test Author");
    CHECK(fz.conns.size() == 2);
    CHECK(fz.conns[0].id == "c1" && fz.conns[0].name == "P1");
    CHECK(fz.conns[0].hasBB && fz.conns[1].hasBB);
    CHECK(fz.conns[0].bb.x < fz.conns[1].bb.x);  // artwork order survives
    CHECK(!fz.bbGfx.empty());
    CHECK(meshCount(fz) > 0);  // filled SVG shapes become triangle soups
    CHECK(fz.buses.size() == 1 && fz.buses[0].size() == 2);

    // 2. the same through a real .fzpz file
    const std::string zipped = makeZip(partFiles());
    const std::string path = writeTemp(zipped, ".fzpz");
    FzPart fromFile;
    CHECK(loadFritzingPart(path, fromFile, &err));
    CHECK(fromFile.conns.size() == 2 && meshCount(fromFile) > 0);
    std::filesystem::remove(path);

    // 3. a damaged archive fails with a readable reason
    {
        const std::string broken = zipped.substr(0, zipped.size() / 2);
        const std::string bad = writeTemp(broken, ".fzpz");
        FzPart out;
        err.clear();
        CHECK(!loadFritzingPart(bad, out, &err));
        CHECK(!err.empty());
        std::filesystem::remove(bad);
    }

    // 4. missing artwork is reported, not silently accepted
    {
        auto files = partFiles();
        files.erase("svg.breadboard.demo.svg");
        FzPart out;
        err.clear();
        CHECK(!parseFritzingPart(files, out, &err));
        CHECK(err.find("missing") != std::string::npos);
    }

    // 5. too many members: refuse the archive instead of unpacking it
    {
        std::map<std::string, std::string> many;
        for (int i = 0; i < 513; i++) many["f" + std::to_string(i) + ".txt"] = "x";
        many["part.fzp"] = fzpXml();
        const std::string big = writeTemp(makeZip(many), ".fzpz");
        FzPart out;
        err.clear();
        CHECK(!loadFritzingPart(big, out, &err));
        CHECK(err.find("at most") != std::string::npos);
        std::filesystem::remove(big);
    }

    std::cout << "PASS: fritzing parser (members, .fzpz, corrupt archive, missing artwork, member limit)\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "FAIL: " << e.what() << '\n';
    return 1;
}
