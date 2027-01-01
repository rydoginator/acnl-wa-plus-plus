#include "support.hpp"
#include "native_fs.hpp"
#include "trampoline_table.hpp"

// Called once from HeapInit, before the high-level game file loader exists.
// LayeredFS can expose the 3GX's replacement font even when the plugin has
// not enlarged FontHeap yet. Use the existing FS session for metadata only.
extern "C" __attribute__((target("thumb"))) u32 sizeMessageFontHeap(u32 requested) {
    using namespace furniture::fs;
    if (requested != 0xf0000 && requested != 0x145000)
        return requested;
    Archive sd;
    if (static_cast<s32>(OpenArchive(9, sd)) < 0)
        return requested;
    static constexpr char path[] =
        "/luma/titles/" OF_titlePath "/romfs/Font/Garden_msg_size16.bcfnt";
    U32 file;
    if (static_cast<s32>(OpenFile(sd, path, 1, file)) >= 0) {
        U64 bytes;
        FileSize(file, bytes); // native_fs returns zero bytes on failure
        if (bytes == 0x15a160)
            requested = 0x169000; // Vapecord's budget, also recognized by createGraphicsHeap
        CloseFile(file);
    }
    CloseArchive(sd);
    return requested;
}

extern "C" void* memcpy(void* d, const void* s, size_t length) {
    auto* a = (u8*)d;
    auto* b = (const u8*)s;
    while (length--)
        *a++ = *b++;
    return d;
}
extern "C" void* memset(void* d, int v, size_t length) {
    auto* a = (u8*)d;
    while (length--)
        *a++ = u8(v);
    return d;
}
extern "C" int memcmp(const void* a, const void* b, size_t length) {
    auto* x = (const u8*)a;
    auto* y = (const u8*)b;
    while (length--) {
        if (*x != *y)
            return int(*x) - int(*y);
        ++x;
        ++y;
    }
    return 0;
}
extern "C" size_t strlen(const char* p) {
    size_t length = 0;
    while (p[length])
        ++length;
    return length;
}
extern "C" int strcmp(const char* a, const char* b) {
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return int(u8(*a)) - int(u8(*b));
}
extern "C" u64 __aeabi_lmul(u64 a, u64 b) {
    return a * b;
}
extern "C" u64 __aeabi_uread8(const void* p) {
    u64 value;
    memcpy(&value, p, sizeof(value));
    return value;
}
// Watch the argument order here. ARM passes the length before the fill byte.
extern "C" void __aeabi_memset(void* p, size_t length, int c) {
    memset(p, c, length);
}
extern "C" void __aeabi_memset4(void* p, size_t length, int c) {
    memset(p, c, length);
}
extern "C" void __aeabi_memset8(void* p, size_t length, int c) {
    memset(p, c, length);
}
extern "C" void __aeabi_memclr(void* p, size_t length) {
    memset(p, 0, length);
}
extern "C" void __aeabi_memclr4(void* p, size_t length) {
    memset(p, 0, length);
}
extern "C" void __aeabi_memclr8(void* p, size_t length) {
    memset(p, 0, length);
}
extern "C" u32 of_div(u32 n, u32 d, u32* rem) {
    u32 q = 0, r = 0;
    if (d)
        for (int i = 31; i >= 0; --i) {
            const bool high = (r >> 31) != 0;
            r = (r << 1) | ((n >> i) & 1);
            if (high || r >= d) {
                r -= d;
                q |= 1u << i;
            }
        }
    *rem = d ? r : n;
    return q;
}
u32 ofStartupHandle;
extern "C" int ofProtectGates(u32, u32);
extern "C" void ofSyncCode(u32, u32, u32);
namespace of_support {
unsigned hookCount = 0;
static Hook* pending[OF_HOOK_COUNT]{};
namespace {
bool Mapped(u32 p, u32 n, u32 perm) {
    if (p >= 0x100000 && p < OF_stockEnd)
        return StockRange(p, n, perm);
    MemInfo m{};
    PageInfo page{};
    return p && n && !R_FAILED(svcQueryMemory(&m, &page, p)) && p >= m.base_addr &&
           p - m.base_addr < m.size && n <= m.size - (p - m.base_addr) && (m.perm & perm) == perm;
}
u32 ArmBranch(u32 a, u32 b, bool link = false) {
    if ((a | b) & 3)
        return 0;
    const int64_t d = int64_t(b) - a - 8;
    if (d < -(1 << 25) || d >= (1 << 25))
        return 0;
    return (link ? 0xeb000000u : 0xea000000u) | ((u32(d) >> 2) & 0xffffff);
}
__attribute__((target("thumb"))) void AppendNumber(string& s, u32 n, unsigned base,
                                                   unsigned width) {
    char a[32];
    unsigned len = 0;
    do {
        u32 rem;
        n = of_div(n, base, &rem);
        a[len++] = "0123456789ABCDEF"[rem];
    } while (n);
    while (width > len && width-- <= 32)
        s.put('0');
    while (len)
        s.put(a[--len]);
}
__attribute__((target("thumb"))) string VFormat(const char* fmt, va_list arguments) {
    string result;
    while (*fmt) {
        if (*fmt != '%') {
            result.put(*fmt++);
            continue;
        }
        ++fmt;
        unsigned width = 0;
        while (*fmt >= '0' && *fmt <= '9')
            width = width * 10 + (*fmt++ - '0');
        switch (*fmt) {
        case 's':
            result.append(va_arg(arguments, const char*));
            break;
        case 'u':
            AppendNumber(result, va_arg(arguments, u32), 10, width);
            break;
        case 'd': {
            auto v = va_arg(arguments, int);
            if (v < 0) {
                result.put('-');
                AppendNumber(result, 0u - u32(v), 10, width);
            } else
                AppendNumber(result, v, 10, width);
            break;
        }
        case 'X':
        case 'x':
            AppendNumber(result, va_arg(arguments, u32), 16, width);
            break;
        case '%':
            result.put('%');
            break;
        default:
            result.put('?');
            break;
        }
        if (*fmt)
            ++fmt;
    }
    return result;
}
} // namespace
string Utils::Format(const char* fmt, ...) {
    va_list arguments;
    va_start(arguments, fmt);
    auto result = VFormat(fmt, arguments);
    va_end(arguments);
    return result;
}
bool Process::Read32(u32 p, u32& out) {
    if (!Mapped(p, 4, 1))
        return false;
    out = *reinterpret_cast<const volatile u32*>(p);
    return true;
}
bool Process::Read8(u32 p, u8& out) {
    if (!Mapped(p, 1, 1))
        return false;
    out = *reinterpret_cast<const volatile u8*>(p);
    return true;
}
bool Process::Patch(u32 p, u32 value) {
    if (p & 3)
        return false;
    if (Mapped(p, 4, 3)) {
        *reinterpret_cast<volatile u32*>(p) = value;
        ofSyncCode(p, p, 4);
        return *reinterpret_cast<const volatile u32*>(p) == value;
    }
    // ACNL maps CRO code from native heap backing at heap base plus the
    // offset relative to the relocated image end. Only write a verified alias.
    if (p < 0x00bfa000 || p >= 0x08000000 || !Mapped(p, 4, 1))
        return false;
    const u32 backing = p + 0x08000000 - 0x00bfa000;
    if (!Mapped(backing, 4, 3) || *reinterpret_cast<const volatile u32*>(p) !=
                                      *reinterpret_cast<const volatile u32*>(backing))
        return false;
    const u32 old = *reinterpret_cast<const volatile u32*>(backing);
    *reinterpret_cast<volatile u32*>(backing) = value;
    ofSyncCode(backing, p, 4);
    if (*reinterpret_cast<const volatile u32*>(p) == value)
        return true;
    *reinterpret_cast<volatile u32*>(backing) = old;
    ofSyncCode(backing, p, 4);
    return false;
}
void OSD::Notify(const char* p) {
    string m("OF GAME ");
    m.append(p);
    m.put('\n');
    furniture::fs::Trace(m.c_str(), m.size());
}
// Luma changes hardware page access only. Validate the actual RW alias
// and restrict requests to our linked entry points and gateway page.
constexpr u32 GatePermission = MEMPERM_READWRITE;
// Internal startup checks can use Thumb. Native hook entry points stay ARM.
__attribute__((target("thumb"))) HookResult Hook::Enable() {
    if (enabled)
        return HookResult::Success;
    for (const auto& s : of_trampoline::sites)
        if (s.site == site) {
            // The static IPS already installed native passthrough gateways. Only
            // redirect a gateway after checking its original instruction and target.
            const bool linked = s.linked;
            const u32 siteWord = ArmBranch(site, s.gateway, linked),
                      originalWord = ArmBranch(s.gateway, s.original);
            u32 a, b;
            if (!siteWord || !originalWord || !Process::Read32(site, a) ||
                !Process::Read32(s.gateway, b) || a != siteWord || b != originalWord)
                return HookResult::Failure;
            const u32 next = ArmBranch(s.gateway, callback);
            if (callback < 0xafa000 || callback >= 0xb11800 || (s.gateway & ~2047u) != 0xb11800 ||
                !Mapped(callback, 4, MEMPERM_READWRITE))
                return HookResult::Failure;
            if (!next || !Mapped(s.gateway, 4, GatePermission) || hookCount >= OF_HOOK_COUNT)
                return HookResult::Failure;
            for (unsigned i = 0; i < hookCount; ++i)
                if (pending[i]->site == site)
                    return HookResult::Failure;
            saved = b;
            gateway = s.gateway;
            enabled = true;
            // Queue it for now. If the next hook fails we can still back out without redirecting this one.
            pending[hookCount++] = this;
            return HookResult::Success;
        }
    return HookResult::Failure;
}
// During single-threaded startup no gateway runs until the entire batch
// (or rollback) is published below. Later individual patches still sync.
static bool WriteStartupGateway(u32 addr, u32 op) {
    if ((addr & ~0x7fcu) != 0xb11800 || !Mapped(addr, 4, GatePermission))
        return false;
    auto* word = reinterpret_cast<volatile u32*>(addr);
    *word = op;
    return *word == op;
}
bool ActivateHooks() {
    // All preconditions are validated before the first native redirect. At this
    // point startup has not returned to the game or started its worker threads.
    if (hookCount != OF_HOOK_COUNT)
        return false;
    for (unsigned i = 0; i < hookCount; ++i) {
        auto& h = *pending[i];
        u32 op;
        if (!Process::Read32(h.gateway, op) || op != h.saved ||
            !Mapped(h.gateway, 4, GatePermission))
            return false;
    }
    bool complete = true;
    for (unsigned i = 0; i < hookCount; ++i) {
        auto& h = *pending[i];
        if (!WriteStartupGateway(h.gateway, ArmBranch(h.gateway, h.callback))) {
            complete = false;
            for (unsigned j = 0; j <= i; ++j) {
                auto& old = *pending[j];
                if (WriteStartupGateway(old.gateway, old.saved))
                    old.active = false;
                else {
                    asm volatile("svc 0x03");  // ExitProcess
                    __builtin_unreachable();
                }
            }
            break;
        }
        h.active = true;
    }
    ofSyncCode(0xb11000, 0xb11000, 4096);
    return complete;
}
void Hook::Disable() {
    if (!enabled)
        return;
    if (active && !Process::Patch(gateway, saved))
        return;
    active = enabled = false;
    for (unsigned i = 0; i < hookCount; ++i)
        if (pending[i] == this) {
            pending[i] = pending[--hookCount];
            pending[hookCount] = nullptr;
            break;
        }
}
} // namespace of_support

extern "C" int __cxa_guard_acquire(u32* p) {
    for (;;) {
        u32 state = __atomic_load_n(p, __ATOMIC_ACQUIRE);
        if (state & 1)
            return 0;
        if (!state &&
            __atomic_compare_exchange_n(p, &state, 2, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return 1;
    }
}
extern "C" void __cxa_guard_release(u32* p) {
    __atomic_store_n(p, 1, __ATOMIC_RELEASE);
}
