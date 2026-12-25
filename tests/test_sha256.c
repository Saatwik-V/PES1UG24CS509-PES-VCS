// test_sha256.c - known-answer tests for the SHA-256 implementation.
// Expected digests come from NIST FIPS 180-4 examples and from Python's hashlib.
#include "testlib.h"
#include "sha256.h"

static void hex(const uint8_t *d, char *out) {
    for (int i = 0; i < 32; i++) sprintf(out + 2 * i, "%02x", d[i]);
}

static void check_repeat_a(size_t n, const char *want) {
    char *buf = malloc(n ? n : 1);
    memset(buf, 'a', n);
    uint8_t d[32];
    char h[65];
    sha256_hash(buf, n, d);
    hex(d, h);
    CHECK_STR(h, want);
    free(buf);
}

int main(void) {
    uint8_t d[32];
    char h[65];

    // FIPS 180-4 examples
    sha256_hash("abc", 3, d); hex(d, h);
    CHECK_STR(h, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    sha256_hash("", 0, d); hex(d, h);
    CHECK_STR(h, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    const char *two_block = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    sha256_hash(two_block, strlen(two_block), d); hex(d, h);
    CHECK_STR(h, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

    // Padding boundaries: 55 bytes still fits one block, 56 needs a second one,
    // 63/64/65 straddle the block size, 119/120 straddle two blocks.
    check_repeat_a(1,   "ca978112ca1bbdcafac231b39a23dc4da786eff8147c4e72b9807785afee48bb");
    check_repeat_a(55,  "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318");
    check_repeat_a(56,  "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a");
    check_repeat_a(57,  "f13b2d724659eb3bf47f2dd6af1accc87b81f09f59f2b75e5c0bed6589dfe8c6");
    check_repeat_a(63,  "7d3e74a05d7db15bce4ad9ec0658ea98e3f06eeecf16b4c6fff2da457ddc2f34");
    check_repeat_a(64,  "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb");
    check_repeat_a(65,  "635361c48bb9eab14198e76ea8ab7f1a41685d6ad62aa9146d301d4f17eb0ae0");
    check_repeat_a(119, "31eba51c313a5c08226adf18d4a359cfdfd8d2e816b13f4af952f7ea6584dcfb");
    check_repeat_a(120, "2f3d335432c70b580af0e8e1b3674a7c020d683aa5f73aaaedfdc55af904c21c");
    check_repeat_a(128, "6836cf13bac400e9105071cd6af47084dfacad4e5e302c94bfed24e013afb73e");

    // One million 'a', fed in odd-sized chunks through the streaming API.
    Sha256 c;
    sha256_init(&c);
    char chunk[997];
    memset(chunk, 'a', sizeof chunk);
    size_t left = 1000000;
    while (left) {
        size_t n = left < sizeof chunk ? left : sizeof chunk;
        sha256_update(&c, chunk, n);
        left -= n;
    }
    sha256_final(&c, d); hex(d, h);
    CHECK_STR(h, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");

    // Streaming must equal one-shot for every split point of a 200-byte message.
    uint8_t msg[200], want[32];
    for (int i = 0; i < 200; i++) msg[i] = (uint8_t)(i * 7 + 3);
    sha256_hash(msg, sizeof msg, want);
    int all_equal = 1;
    for (size_t split = 0; split <= sizeof msg; split++) {
        sha256_init(&c);
        sha256_update(&c, msg, split);
        sha256_update(&c, msg + split, sizeof msg - split);
        sha256_final(&c, d);
        if (memcmp(d, want, 32) != 0) all_equal = 0;
    }
    CHECK(all_equal);

    return t_report("test_sha256");
}
