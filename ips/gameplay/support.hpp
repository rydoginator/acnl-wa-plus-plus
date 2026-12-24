#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using s32 = int32_t;
using s8 = int8_t;
using s16 = int16_t;
using s64 = int64_t;
extern "C" void* memcpy(void*, const void*, size_t);
extern "C" void* memset(void*, int, size_t);
extern "C" int memcmp(const void*, const void*, size_t);
extern "C" size_t strlen(const char*);
extern "C" int strcmp(const char*, const char*);
inline void* operator new(size_t, void* p) noexcept {
    return p;
}
inline void operator delete(void*, void*) noexcept {}
extern "C" volatile u32 ofBoot[26];
namespace of_support {
using ::memcmp;
using ::memcpy;
using ::memset;
using ::strcmp;
using ::strlen;

// No heap or plugin ownership crosses the standalone/debug ABI.
template <class T> struct atomic {
    T value{};
    constexpr atomic() = default;
    constexpr atomic(T v) : value(v) {}
    T load() const {
        T out;
        __atomic_load(&value, &out, __ATOMIC_SEQ_CST);
        return out;
    }
    void store(T v) {
        __atomic_store(&value, &v, __ATOMIC_SEQ_CST);
    }
    T exchange(T v) {
        return __atomic_exchange_n(&value, v, __ATOMIC_SEQ_CST);
    }
    bool compare_exchange_strong(T& x, T v) {
        return __atomic_compare_exchange_n(&value, &x, v, false, __ATOMIC_SEQ_CST,
                                           __ATOMIC_SEQ_CST);
    }
    T fetch_add(T v) {
        return __atomic_fetch_add(&value, v, __ATOMIC_SEQ_CST);
    }
};
template <class T> constexpr T min(T a, T b) {
    return a < b ? a : b;
}
template <class T> constexpr T max(T a, T b) {
    return a > b ? a : b;
}
template <class T> constexpr T min(T first, T second, T third) {
    return min(first, min(second, third));
}
template <class T, size_t N> constexpr T* begin(T (&a)[N]) {
    return a;
}
template <class T, size_t N> constexpr T* end(T (&a)[N]) {
    return a + N;
}
template <class It, class T> It find(It a, It b, const T& v) {
    while (a != b && *a != v)
        ++a;
    return a;
}
template <class It, class T, class C> It lower_bound(It a, It b, const T& v, C comp) {
    while (a < b) {
        It m = a + (b - a) / 2;
        if (comp(*m, v))
            a = m + 1;
        else
            b = m;
    }
    return a;
}
inline int abs(int v) {
    return v < 0 ? -v : v;
}
inline float fabs(float v) {
    return __builtin_fabsf(v);
}
inline long lround(float v) {
    return static_cast<long>(v + (v < 0 ? -0.5f : 0.5f));
}
struct string {
    // Leave room for the null even if we run out of space halfway through a message.
    char data[1024]{};
    unsigned n{};
    string() = default;
    string(const char* p) {
        append(p);
    }
    void append(const char* p) {
        if (p)
            while (*p && n + 1 < sizeof(data))
                data[n++] = *p++;
        data[n] = 0;
    }
    void put(char c) {
        if (n + 1 < sizeof(data)) {
            data[n++] = c;
            data[n] = 0;
        }
    }
    const char* c_str() const {
        return data;
    }
    unsigned size() const {
        return n;
    }
    bool empty() const {
        return !n;
    }
    string& operator+=(const char* p) {
        append(p);
        return *this;
    }
    string& operator+=(const string& p) {
        append(p.data);
        return *this;
    }
};
inline string operator+(string a, const char* b) {
    a += b;
    return a;
}
inline string operator+(string a, const string& b) {
    a += b;
    return a;
}
inline string operator+(const char* a, const string& b) {
    string r(a);
    r += b;
    return r;
}
// Stable node addresses are required by native actor creation arguments. Use a
// bounded intrusive free list, not vector relocation or a stage-owned heap.
template <class T, unsigned N> class StableList {
    struct Node {
        Node* prev;
        Node* next;
        alignas(T) unsigned char bytes[sizeof(T)];
        T& value() {
            return *reinterpret_cast<T*>(bytes);
        }
    };
    Node* nodes{};
    unsigned limit{N};

  public:
    static constexpr unsigned bytes = sizeof(Node) * N;
    // Bind only between scenes, after the last native actor has gone.
    static constexpr unsigned nodeBytes = sizeof(Node);
    T* fromStart(const void* p) const {
        const u32 delta = u32(p) - u32(nodes) - offsetof(Node, bytes);
        if (!nodes || delta >= limit * nodeBytes || delta % nodeBytes)
            return nullptr;
        return &nodes[delta / nodeBytes].value();
    }
    void bind(void* mem, unsigned capacity = N) {
        limit = capacity;
        nodes = static_cast<Node*>(mem);
        free = nullptr;
        initialized = false;
    }

  private:
    Node* first{};
    Node* last{};
    Node* free{};
    unsigned count{};
    bool initialized{};
    void init() {
        if (initialized)
            return;
        for (unsigned i = 0; i < limit; ++i)
            nodes[i].next = i + 1 < limit ? &nodes[i + 1] : nullptr;
        free = nodes;
        initialized = true;
    }

  public:
    struct iterator {
        Node* p{};
        T& operator*() const {
            return p->value();
        }
        T* operator->() const {
            return &p->value();
        }
        iterator& operator++() {
            p = p->next;
            return *this;
        }
        bool operator!=(iterator b) const {
            return p != b.p;
        }
        bool operator==(iterator b) const {
            return p == b.p;
        }
    };
    iterator begin() const {
        return {first};
    }
    iterator end() const {
        return {};
    }
    bool empty() const {
        return !first;
    }
    bool full() const {
        return count >= limit;
    }
    T& emplace_back() {
        init();
        Node* p = free;
        if (!p)
            __builtin_trap();
        free = p->next;
        p->prev = last;
        p->next = nullptr;
        if (last)
            last->next = p;
        else
            first = p;
        last = p;
        ++count;
        return *new (p->bytes) T{};
    }
    iterator erase(iterator i) {
        Node* p = i.p;
        Node* next = p->next;
        if (p->prev)
            p->prev->next = next;
        else
            first = next;
        if (next)
            next->prev = p->prev;
        else
            last = p->prev;
        p->value().~T();
        p->next = free;
        free = p;
        --count;
        return {next};
    }
    void pop_back() {
        erase({last});
    }
    void clear() {
        while (first)
            erase({first});
    }
};
} // namespace of_support
// Item's existing on-disk/native ABI: ID then flags (two halfwords).
struct Item {
    u16 ID{}, Flags{};
    constexpr Item() = default;
    constexpr Item(u32 id, u16 flags = 0) : ID(u16(id)), Flags(flags) {};
    bool operator==(const Item& b) const {
        // Two copies of the same chair can have different customizations.
        return ID == b.ID && Flags == b.Flags;
    }
    bool operator!=(const Item& b) const {
        return !(*this == b);
    }
};
static_assert(sizeof(Item) == 4);
struct MemInfo {
    u32 base_addr, size, perm, state;
};
struct PageInfo {
    u32 flags;
};
constexpr u32 MEMPERM_READ = 1, MEMPERM_WRITE = 2, MEMPERM_READWRITE = 3, MEMPERM_READEXECUTE = 5,
              MEMPERM_DONTCARE = 0, MEMOP_ALLOC_LINEAR = 0x10003, MEMOP_FREE = 1;
// The stock bootstrap authenticates the layout before calling the payload.
// Luma's MMU permissions and QueryMemory metadata need not be identical.
inline bool StockRange(u32 p, u32 n, u32 perm) {
    if (!n || p < 0x100000 || p >= OF_stockEnd)
        return false;
    const u32 end = p < OF_roBase ? OF_roBase : p < OF_dataBase ? OF_dataBase : OF_stockEnd;
    const u32 flags = p < OF_roBase ? 5 : p < OF_dataBase ? 1 : 3;
    return n <= end - p && (flags & perm) == perm;
}
inline bool R_FAILED(u32 r) {
    return (r >> 31) != 0;
}
extern "C" u32 svcQueryMemory(MemInfo*, PageInfo*, u32);
extern "C" u32 svcControlMemory(u32*, u32, u32, u32, u32, u32);
namespace of_support {
template <class T, unsigned N> struct PoolPtr {
    struct Slot {
        bool used;
        alignas(T) unsigned char bytes[sizeof(T)];
    };
    static inline Slot* slots{};
    static inline unsigned capacity{};
    static constexpr unsigned bytes = sizeof(Slot) * N;
    static void bind(void* mem, unsigned count) {
        slots = static_cast<Slot*>(mem);
        capacity = count;
        for (unsigned i = 0; i < count; ++i)
            slots[i].used = false;
    }
    T* ptr{};
    unsigned index{};
    PoolPtr() = default;
    PoolPtr(const PoolPtr&) = delete;
    PoolPtr& operator=(const PoolPtr&) = delete;
    ~PoolPtr() {
        if (ptr) {
            ptr->~T();
            slots[index].used = false;
        }
    }
    explicit operator bool() const {
        return ptr != nullptr;
    }
    T* operator->() const {
        return ptr;
    }
    T& operator*() const {
        return *ptr;
    }
    bool create() {
        if (ptr)
            return true;
        for (unsigned i = 0; i < capacity; ++i)
            if (!slots[i].used) {
                slots[i].used = true;
                index = i;
                ptr = new (slots[i].bytes) T{};
                return true;
            }
        return false;
    }
};
enum class HookResult { Success, Failure };
constexpr unsigned USE_LR_TO_RETURN = 1;
struct Hook {
    u32 site{}, callback{}, saved{};
    u32 gateway : 30;
    u32 enabled : 1;
    u32 active : 1;
    Hook& Initialize(u32 s, u32 c) {
        site = s;
        callback = c;
        return *this;
    }
    Hook& InitializeForMitm(u32 s, u32 c) {
        return Initialize(s, c);
    }
    Hook& SetFlags(unsigned) {
        return *this;
    }
    HookResult Enable();
    void Disable();
    bool IsEnabled() const {
        return enabled;
    }
};
bool ActivateHooks();
struct Process {
    static bool Read32(u32, u32&);
    static bool Read8(u32, u8&);
    static bool Patch(u32, u32);
};
struct Utils {
    static u32 Search(u32 start, u32 size, const u8* pattern, u32 n) {
        for (u32 i = 0; n <= size && i <= size - n; ++i)
            if (!memcmp(reinterpret_cast<const void*>(start + i), pattern, n))
                return start + i;
        return 0;
    }
    static string Format(const char* fmt, ...);
};
struct OSD {
    static void Notify(const char*);
    static void Notify(const string& s) {
        Notify(s.c_str());
    }
};
} // namespace of_support
