"""Tests for symbols and selected interfaces from the open QNX sysroot."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class ToolchainStubTests(unittest.TestCase):
    def test_resource_functions_are_exported_but_callback_fields_are_not(self):
        with tempfile.TemporaryDirectory() as directory:
            subprocess.run([sys.executable, str(ROOT / "toolchain/runtime/mkstub.py"),
                            str(ROOT / "toolchain/sysroot/usr/include"), directory],
                           check=True, capture_output=True)
            source = (Path(directory) / "libc.c").read_text()
            for name in ("dispatch_create", "dispatch_block", "dispatch_handler", "dispatch_timeout",
                         "dispatch_destroy", "dispatch_context_alloc", "dispatch_context_free",
                         "resmgr_attach", "resmgr_detach", "iofunc_func_init", "iofunc_attr_init",
                         "pthread_create"):
                with self.subTest(name=name):
                    self.assertIn("void %s(void) {}" % name, source)
            self.assertNotIn("void _unblock(void) {}", source)

    def test_byte_order_conversions_evaluate_once_and_support_function_pointers(self):
        source = r"""
#include <arpa/inet.h>
int main(void) {
    _Uint16t a = 0x1234, b = 0x1234;
    _Uint32t c = 0x12345678, d = 0x12345678;
    _Uint16t (*convert16)(_Uint16t) = &htons;
    _Uint32t (*convert32)(_Uint32t) = &htonl;
    if (htons(a++) != 0x3412 || a != 0x1235 ||
        ntohs(b++) != 0x3412 || b != 0x1235 ||
        htonl(c++) != 0x78563412U || c != 0x12345679U ||
        ntohl(d++) != 0x78563412U || d != 0x12345679U)
        return 1;
    if (convert16(0xabcd) != 0xcdab ||
        convert32(0x01020304U) != 0x04030201U)
        return 2;
    return 0;
}
"""
        with tempfile.TemporaryDirectory() as directory:
            for compiler, language, standard in (("cc", "c", "c99"), ("c++", "c++", "c++98")):
                with self.subTest(language=language):
                    executable = Path(directory) / language
                    subprocess.run([compiler, "-x", language, "-std=" + standard, "-Wall", "-Wextra", "-Werror",
                                    "-I", str(ROOT / "toolchain/sysroot/usr/include"), "-o", str(executable), "-"],
                                   input=source, text=True, check=True, capture_output=True)
                    subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    unittest.main()
