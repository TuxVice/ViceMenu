// src/system/sha256.h against the FIPS 180-2 vectors: build/test_system_sha256
#include <string>

#include "../../src/system/sha256.h"
#include "support/check.h"
#include "support/files.h"

using test::check;

int main() {
    check(vm::sha256Text("") == "E3B0C44298FC1C149AFBF4C8996FB92427AE41E4649B934CA495991B7852B855", "sha256: nothing");
    check(vm::sha256Text("abc") == "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD", "sha256: abc");
    check(vm::sha256Text("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
              "248D6A61D20638B8E5C026930C3E6039A33CE45964FF2167F6ECEDD419DB06C1",
          "sha256: 56 bytes, the padding in a block of its own");
    check(vm::sha256Text(std::string(1000000, 'a')) == "CDC76E5C9914FB9281A1C7E284D73E67F1809A48A497200E046D39CCC7112CD0",
          "sha256: a million bytes");

    // pieces that cross the 64 byte blocks give the same hash as the whole
    const std::string text(200, 'x');
    vm::Sha256 h;
    h.add(text.data(), 3), h.add(text.data() + 3, 70), h.add(text.data() + 73, 127);
    check(h.hex() == vm::sha256Text(text), "sha256: added in pieces");

    const std::string root = test::tempRoot("vm-sha256");
    test::put(root + "/abc.txt", "abc");
    check(vm::sha256Of(root + "/abc.txt") == vm::sha256Text("abc"), "sha256: a file");
    check(vm::sha256Of(root + "/missing.txt").empty(), "sha256: a file that isn't there");
    std::error_code e;
    std::filesystem::remove_all(root, e);
    return test::done();
}
