// Identity of the two disc releases the game program can be translated from: names, sizes and SHA-256 only.
#pragma once
#include <cstdint>
#include <string>
static const char* KNOWN_ID = "BCES00104";
struct KnownFile { const char* path; uint64_t size; bool required; const char* sha; };
// elf_*: EMAIN.elf as a whole file; elf_load: only the bytes its program headers load (tools differ in what they append)
struct KnownRelease { const char* version; uint64_t elf_size; const char* elf_sha; const char* elf_load; KnownFile files[11]; };
static const int KNOWN_SELF = 7;   // EMAIN.SELF in files[]
static const KnownRelease KNOWN_RELEASES[] = {
    {"01.00", 17156816, "4fc824e73bfd637b1c5764218ea53a6df94b50c63dcda7edd0bcc9fe36987316",
     "451a9ed343736425bf4d59c5e7bf401d81cfa12d6bf1148555077017a4eade60",
     {
     {"PS3_DISC.SFB", 1536, false, "b796668aaa6a89672f28eb380ab7d5a9c430d6fb5d45c91d261506d278792ce7"},
     {"PS3_GAME/PARAM.SFO", 1040, true, "e357563acde8efa040ccd130347fa7eccdc1ddcfe10eab949c6b57d8fa15b006"},
     {"PS3_GAME/ICON0.PNG", 20392, false, "d709979a49e7b26d0b29c9ee40ebadd5a81cf03a1426426f70d56dade1184887"},
     {"PS3_GAME/PIC0.PNG", 96242, false, "078c05b68bc52e9b3796455bda11b97167efb203855dd32d2f1da02f08960dcc"},
     {"PS3_GAME/PIC2.PNG", 30395, false, "9d8405f57777375c173a18093ad36c6ff9abf051706a1b2e2bef38435918eb89"},
     {"PS3_GAME/PS3LOGO.DAT", 5120, false, "e08430957ac3f4ee719dc2ed04d3443c395dd3b997d8f34f68a1b5c37d92f425"},
     {"PS3_GAME/USRDIR/EBOOT.BIN", 423144, true, "affa7b6873282fa38e713eae7f6890ed1a818d22d949af138e4412622e086d98"},
     {"PS3_GAME/USRDIR/EMAIN.SELF", 17159248, true, "70e01e3bae3f73805e4195d12d7dc1d2ef3bd95d55f9c681f9a6f7c73aefdc3f"},
     {"PS3_GAME/USRDIR/GT.VOL", 1946765312ull, true, "c904b7a46522fd027ec7a12603df71a2d0a93755bc6e21153d250b08adb56154"},
     {"PS3_GAME/USRDIR/TV.DAT", 4220491776ull, true, "f70a1ad36acdfa06d6493f18108652206a9b108ab1bd4a95928280fc12adc112"},
     {"PS3_UPDATE/PS3UPDAT.PUP", 268435456, false, "bf7e08e33a173a86e11d42af0c0f1d4d7c252c5b1ca60da3d3f9c07bfdfad804"},
     }},
    {"03.00", 20452400, "9ad974301bb132b200d986342c77e44fa9a336c37c481febaf1c4ba57ef46285",
     "39306dfbff03b24360fa118f3291b43bf22c47e4a2c55bf4dfa033c167a91b99",
     {
     {"PS3_DISC.SFB", 1536, false, "b796668aaa6a89672f28eb380ab7d5a9c430d6fb5d45c91d261506d278792ce7"},
     {"PS3_GAME/PARAM.SFO", 1040, true, "41203a1633878c86ae96cc5e5ebe8925b8e192e6eb48efce4832881cf67f4bda"},
     {"PS3_GAME/ICON0.PNG", 20392, false, "d709979a49e7b26d0b29c9ee40ebadd5a81cf03a1426426f70d56dade1184887"},
     {"PS3_GAME/PIC0.PNG", 96242, false, "078c05b68bc52e9b3796455bda11b97167efb203855dd32d2f1da02f08960dcc"},
     {"PS3_GAME/PIC2.PNG", 30395, false, "9d8405f57777375c173a18093ad36c6ff9abf051706a1b2e2bef38435918eb89"},
     {"PS3_GAME/PS3LOGO.DAT", 5120, false, "e08430957ac3f4ee719dc2ed04d3443c395dd3b997d8f34f68a1b5c37d92f425"},
     {"PS3_GAME/USRDIR/EBOOT.BIN", 423016, true, "d2c66b4468d0a1426054480f8394949d317ced75bd936d1d51084c99fb3d8570"},
     {"PS3_GAME/USRDIR/EMAIN.SELF", 20454832, true, "c646a0ed75e7039a907f446ce377e37caa8fa97ebd3d77a57cc83706d0ce68cc"},
     {"PS3_GAME/USRDIR/GT.VOL", 2108950528ull, true, "2884613e680f1bfbba415ab9e3b1e2711252163151a4bbec4940a715b20b3968"},
     {"PS3_GAME/USRDIR/TV.DAT", 2188996608ull, true, "fcaf012bc1283535cce0eca4432da2c413847f1b894b719425cb8595699b4566"},
     {"PS3_UPDATE/PS3UPDAT.PUP", 268435456, false, "22156f38dba746403c85c8ada9847d69f8f852a95029cef73638b68d0c69e266"},
     }},
};
static inline const KnownRelease* known_release(const std::string& version) {
    for (auto& r : KNOWN_RELEASES) if (version == r.version) return &r;
    return nullptr;
}
