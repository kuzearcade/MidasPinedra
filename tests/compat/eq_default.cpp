#include <cstdio>
#include <cstdint>
struct K { const uint8_t* a; const uint8_t* p[2]; uint8_t f; bool operator==(const K&) const noexcept = default; };
int main() { K x{nullptr,{nullptr,nullptr},4}; K y = x; std::printf("equal=%d\n", (int)(x == y)); return 0; }
