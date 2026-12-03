#include "doc.h"

#include <stdexcept>

// The adapter test exercises the real model and embedded tables, but must not
// read or save part files. Satisfy the unused facade symbols without linking
// the drawing, document-history and image subsystems into this unit test.
std::string readTextFile(const std::string&, bool*) {
    throw std::logic_error("classic adapter test unexpectedly attempted a file read");
}

bool writeTextFile(const std::string&, const std::string&) {
    throw std::logic_error("classic adapter test unexpectedly attempted a file write");
}
