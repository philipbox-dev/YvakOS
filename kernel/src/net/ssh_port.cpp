// ЫвакОС - SSH: память и случайные числа ядра для net/ssh.
#include "ssh/bytes.hpp"
#include "../mem/heap.hpp"
#include "tls.hpp"

namespace yvak::net::ssh {
void* memAlloc(u64 n) { return heap::kmalloc(n); }
void  memFree(void* p) { heap::kfree(p); }
void  randomBytes(void* out, int n) { tls::randomBytes(out, n); }
}
