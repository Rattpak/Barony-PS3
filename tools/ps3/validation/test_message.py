"""Exercise production message formatting with the system compiler under WSL."""
from pathlib import Path
from tempfile import TemporaryDirectory
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def function(name, prefix):
    text = (ROOT / "src" / name).read_text(encoding="utf-8")
    start = text.index("\n" + prefix) + 1
    return text[start:text.index("\n}", start) + 2] + "\n"


PRELUDE = r"""
#include <cassert>
#include <cstring>
#include <string>
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
using Uint32 = unsigned;
struct node_t { void* element; void (*deconstructor)(void*); size_t size; };
struct list_t { node_t slot; } messages;
struct string_t { unsigned time, color; int lines, player; char* data; node_t* node; };
void printlog(const char*) {}
void stringDeconstructor(void*) {}
node_t* list_AddNodeLast(list_t* p) { return &p->slot; }
"""

TEST = r"""
void check(string_t* s, const std::string &expected, int lines) {
    assert(s && s->data && s->data == expected && s->lines == lines);
    free(s->data);
    free(s);
}
int main() {
    check(newString(&messages,0,1,2,"Mana 10% and 20%%\n100%"),"Mana 10% and 20%\n100%",2);
    check(newString(nullptr,0,1,2,"door %d, %s %.2f",12,"time",1.25),"door 12, time 1.25",1);
    std::string wide(1022,'x');
    check(newString(nullptr,0,1,2,"%s\nmore",wide.c_str()),wide,1);
    std::string large(2048,'x');
    check(newString(&messages,0,1,2,large.c_str()),wide,1);
    check(newString(nullptr,0,1,2,""),"",1);
}
"""

if __name__ == "__main__":
    source = PRELUDE + function("messages.cpp", "std::string messageSanitizePercentSign(")
    source += function("objects.cpp", "string_t* newString(") + TEST
    with TemporaryDirectory() as folder:
        out = Path(folder) / "messages"
        subprocess.run(["g++", "-std=c++17", "-Werror=varargs", "-fsanitize=address,undefined",
                        "-fno-sanitize-recover=all", "-x", "c++", "-", "-o", out],
                       input=source, text=True, check=True)
        subprocess.run([out], check=True)
    print("PASS newString arguments, percent escaping, line counts and bounded output")
