Import("env")

from pathlib import Path

# ricmoo/QRCode typedefs bool in C. GCC 15 (Arduino 4.0 / IDF 6.1) defaults to C23,
# where bool is a keyword.
OLD = """#ifndef __cplusplus
typedef unsigned char bool;
static const bool false = 0;
static const bool true = 1;
#endif"""
NEW = """#ifndef __cplusplus
#include <stdbool.h>
#endif"""


def patch_qrcode_headers():
    root = Path(env.subst("$PROJECT_LIBDEPS_DIR"))
    if not root.is_dir():
        return
    for path in root.rglob("qrcode.h"):
        text = path.read_text(encoding="utf-8")
        if OLD not in text:
            continue
        path.write_text(text.replace(OLD, NEW), encoding="utf-8")
        print(f"QRCode C23 bool patch applied: {path}")


patch_qrcode_headers()
