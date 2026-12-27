// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
// Host test of a decoder session of the VideoToolbox host: the whole of VtHost.cpp, its worker thread too, between a player process and
// a decoder device that are models. The player makes its pool's surfaces from the pixel buffer attributes the host asks for (Dpba), as
// CoreVideo does; the device writes its pictures into whatever CAPTURE buffer it is given. Checked: that the pool's surfaces are the
// device's own buffers (direct), so that no picture is copied by the processor.
#undef NDEBUG
#include <cassert>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#include "../board/opd2515/package/qcom_iris/kernel/VtHost.cpp"

struct OpdTask { int unused; };
static OpdTask gPlayer;
task_t kernel_task = nullptr;
int gFailAllocations = 0;
unsigned int memorystatus_vm_pressure_level = 0;
int proc_selfpid(void) { return 1; }
ipc_space_t get_task_ipcspace(task_t) { return nullptr; }
vm_map_t get_task_map(task_t task) { return task; }
kern_return_t mach_port_deallocate(ipc_space_t, mach_port_name_t) { return 0; }

// --- The picture: the stream's size and bit depth, and the device's CAPTURE buffer for it (IrisMedia.cpp G_FMT: rows of the width
// aligned to 128, P010 twice that; the height aligned to 32, the chroma half as many rows after it; whole pages). ---
struct Picture { uint32_t width, height; bool tenBit; };
static Picture gPicture = {854, 480, false};
static uint32_t gFirmwareExtra = 0;   // bytes the firmware's buffer has beyond the formula's (IrisMedia.cpp outputBytes takes the larger)
static uint32_t deviceStride() { return gPicture.tenBit ? (gPicture.width * 2 + 255) & ~255u : (gPicture.width + 127) & ~127u; }
static uint32_t deviceRows() { return (gPicture.height + 31) & ~31u; }
static uint64_t deviceBytes() { return ((uint64_t(deviceStride()) * deviceRows() * 3 / 2 + 4095) & ~uint64_t(4095)) + gFirmwareExtra; }

// --- The player's surfaces, each at its own address: `memory` is what is behind it. ---
constexpr uint64_t SurfaceBase = 0x100000000, SurfaceSpan = 0x2000000;
constexpr uint32_t Surfaces = 120;
struct Layout { uint32_t format; uint64_t size, offset[2], bytesPerRow, rows; };
static std::recursive_mutex gMemoryLock;
static uint32_t gMemory[Surfaces];
static Layout gLayout[Surfaces];
static std::set<uint32_t> gLookedUp;
static std::map<uint64_t, int> gWired, gDeviceHas;

uint64_t guestPage(task_t, uint64_t address) {
    std::lock_guard<std::recursive_mutex> hold(gMemoryLock);
    const uint32_t id = uint32_t((address - SurfaceBase) / SurfaceSpan);
    if (address < SurfaceBase || id >= Surfaces || !gLookedUp.count(id) || (address - SurfaceBase) % SurfaceSpan >= gLayout[id].size) return 0;
    return uint64_t(gMemory[id]) << 32 | ((address - SurfaceBase) % SurfaceSpan & ~uint64_t(4095));
}
void guestWired(uint64_t page, bool wired) {
    std::lock_guard<std::recursive_mutex> hold(gMemoryLock);
    int &n = gWired[page];
    n += wired ? 1 : -1;
    assert(n >= 0 && (n || !gDeviceHas[page]));
    if (!n) gWired.erase(page);
}
void guestFlushed(uint64_t, uint64_t) {}
static size_t wiredPages() { std::lock_guard<std::recursive_mutex> hold(gMemoryLock); return gWired.size(); }
kern_return_t vm_map_region_recurse_64(vm_map_t, uint64_t *address, uint64_t *size, natural_t *, vm_region_submap_info_64_t info,
                                       mach_msg_type_number_t *) {
    std::lock_guard<std::recursive_mutex> hold(gMemoryLock);
    const uint32_t id = uint32_t((*address - SurfaceBase) / SurfaceSpan);
    *address = SurfaceBase + id * SurfaceSpan;
    *size = SurfaceSpan;
    vm_region_submap_short_info_data_64_t out = {4096, gMemory[id], 0};
    memcpy(info, &out, sizeof out);
    return 0;
}

// The surface root's client of the player's process: a lookup answers with the surface's layout (IOSurfaceRootUserClient's).
class SurfaceClient : public IOUserClient2022 {
public:
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArgumentsOpaque *opaque) override {
        IOExternalMethodArguments *a = reinterpret_cast<IOExternalMethodArguments *>(opaque);
        std::lock_guard<std::recursive_mutex> hold(gMemoryLock);
        if (selector != SurfaceLookup) return 0;
        const uint32_t id = uint32_t(a->scalarInput[0]);
        assert(id < Surfaces && gLayout[id].size);
        gLookedUp.insert(id);
        const Layout &l = gLayout[id];
        uint8_t *out = static_cast<uint8_t *>(a->structureOutput);
        auto u64 = [&](uint32_t at, uint64_t v) { memcpy(out + at, &v, 8); };
        auto u32 = [&](uint32_t at, uint32_t v) { memcpy(out + at, &v, 4); };
        u64(0, SurfaceBase + id * SurfaceSpan); u32(0x18, id); u64(0x20, l.size); u32(0x48, l.format); u32(0x58, 2);
        u64(0x88, gPicture.width); u64(0x90, l.rows); u64(0xa0, l.offset[0]); u64(0xa8, l.bytesPerRow);
        u64(0x120, gPicture.width / 2); u64(0x128, l.rows / 2); u64(0x138, l.offset[1]); u64(0x140, l.bytesPerRow);
        return 0;
    }
};
IOUserClient *openTestSurfaceClient(task_t) { return new SurfaceClient; }

// --- The device: a picture for every frame, as soon as it has a CAPTURE buffer, written where that buffer's address leads. ---
struct QcomIrisBuffer { IOMemoryDescriptor *memory; };
struct Device {
    std::recursive_mutex lock;
    bool open = false, outputOn = false, captureOn = false, toldSize = false;
    uint32_t session = 0;
    struct Slot { IOMemoryDescriptor *memory; const QcomIrisBuffer *map; bool queued; } capture[32] = {};
    struct Frame { uint32_t index; int64_t frame; };
    std::deque<Frame> frames;
    std::vector<int64_t> decoded;
    unsigned maps = 0, unmaps = 0, intoPlayer = 0;
} gDevice;
static void (*gSink)(void *, const uint8_t *, uint32_t);

static void hold(Device::Slot &slot, bool on) {
    if (slot.queued == on) return;
    slot.queued = on;
    std::lock_guard<std::recursive_mutex> guard(gMemoryLock);
    for (uint64_t at = 0; at < slot.memory->getLength(); at += 4096)
        if (const uint64_t page = slot.memory->getPhysicalSegment(at, nullptr)) gDeviceHas[page] += on ? 1 : -1;
}
static std::vector<uint8_t> bufferEvent(uint32_t type, uint32_t index, uint32_t bytes, uint32_t flags, int64_t frame) {
    std::vector<uint8_t> e(8 + sizeof(V4l2Buffer));
    V4l2Buffer b = {};
    b.index = index; b.type = type; b.flags = flags; b.sec = frame; b.plane.bytesused = bytes;
    const uint32_t kind = MediaEvtDqbuf;
    memcpy(e.data(), &kind, 4); memcpy(e.data() + 4, &gDevice.session, 4); memcpy(e.data() + 8, &b, sizeof b);
    return e;
}
static std::vector<uint8_t> event(uint32_t type) {
    const uint32_t words[3] = {MediaEvtEvent, gDevice.session, type};
    const uint8_t *p = reinterpret_cast<const uint8_t *>(words);
    return std::vector<uint8_t>(p, p + sizeof words);
}
static void pump() {
    std::vector<std::vector<uint8_t>> events;
    {
        std::lock_guard<std::recursive_mutex> guard(gDevice.lock);
        Device &d = gDevice;
        while (d.open && d.outputOn && !d.frames.empty()) {
            if (!d.captureOn) {
                if (!d.toldSize) { d.toldSize = true; events.push_back(event(EventSourceChange)); }
                break;
            }
            unsigned at = 0;
            while (at < 32 && !d.capture[at].queued) ++at;
            if (at == 32) break;
            const Device::Frame f = d.frames.front();
            // Written: the whole buffer, where the player's address leads to now.
            IOMemoryDescriptor *memory = d.capture[at].memory;
            assert(memory->wired() && memory->getLength() >= deviceBytes());
            if (memory->address()) {
                for (uint64_t o = 0; o < deviceBytes(); o += 4096)
                    assert(memory->getPhysicalSegment(o, nullptr) == guestPage(&gPlayer, memory->address() + o));
                ++d.intoPlayer;
            }
            hold(d.capture[at], false);
            d.decoded.push_back(f.frame);
            d.frames.pop_front();
            events.push_back(bufferEvent(TypeOutputMplane, f.index, 0, 0, 0));
            events.push_back(bufferEvent(TypeCaptureMplane, at, uint32_t(deviceBytes()), 0, f.frame));
        }
    }
    for (const auto &e : events) gSink(nullptr, e.data(), uint32_t(e.size()));
}

unsigned iris_media_devices(void) { return 1; }
bool iris_media_is_up(unsigned) { return true; }
const char *iris_media_card(unsigned) { return "test decoder"; }
void iris_media_set_sink(unsigned, void (*sink)(void *, const uint8_t *, uint32_t), void *) { gSink = sink; }
int iris_media_open(unsigned, uint32_t *session) {
    std::lock_guard<std::recursive_mutex> guard(gDevice.lock);
    assert(!gDevice.open);
    gDevice.open = true;
    gDevice.toldSize = false;
    *session = ++gDevice.session;
    return 0;
}
int iris_media_close(unsigned, uint32_t) {
    std::lock_guard<std::recursive_mutex> guard(gDevice.lock);
    for (Device::Slot &slot : gDevice.capture) { if (slot.memory) hold(slot, false); slot = {}; }
    gDevice.frames.clear();
    gDevice.open = gDevice.outputOn = gDevice.captureOn = false;
    return 0;
}
int iris_media_ioctl(unsigned, uint32_t, uint32_t code, void *payload, uint32_t, uint32_t) {
    {
        std::lock_guard<std::recursive_mutex> guard(gDevice.lock);
        Device &d = gDevice;
        uint32_t *words = static_cast<uint32_t *>(payload);
        if (code == IocEnumFramesizes) return 25;
        if (code == IocGFmt) {
            V4l2Format *f = static_cast<V4l2Format *>(payload);
            f->width = (gPicture.width + 127) & ~127u; f->height = deviceRows();
            f->pixelformat = gPicture.tenBit ? cc("010P") : cc("21VN");
            f->planes[0].bytesperline = deviceStride(); f->planes[0].sizeimage = uint32_t(deviceBytes());
        } else if (code == IocGSelection) {
            words[5] = gPicture.width; words[6] = gPicture.height;
        } else if (code == IocGCtrl) {
            words[1] = 6;
        } else if (code == IocQuerybuf) {
            V4l2Buffer *b = static_cast<V4l2Buffer *>(payload);
            b->plane.length = b->type == TypeCaptureMplane ? uint32_t(deviceBytes()) : OutputBytes;
        } else if (code == IocStreamon) {
            if (words[0] == TypeOutputMplane) d.outputOn = true;
            else d.captureOn = true;
        } else if (code == IocStreamoff && words[0] == TypeCaptureMplane) {
            for (Device::Slot &slot : d.capture) if (slot.memory) hold(slot, false);
            d.captureOn = false;
        } else if (code == IocStreamoff) {
            d.outputOn = false;
        }
    }
    if (code == IocStreamon) pump();
    return 0;
}
int iris_media_qbuf(unsigned, uint32_t, void *buffer, IOMemoryDescriptor *memory, const QcomIrisBuffer *map) {
    {
        std::lock_guard<std::recursive_mutex> guard(gDevice.lock);
        const V4l2Buffer *b = static_cast<const V4l2Buffer *>(buffer);
        if (b->type == TypeOutputMplane) {
            gDevice.frames.push_back({b->index, b->sec});
        } else {
            Device::Slot &slot = gDevice.capture[b->index];
            assert(!slot.queued && memory->wired() && (!map || map->memory == memory));
            slot = {memory, map, false};
            hold(slot, true);
        }
    }
    pump();
    return 0;
}
int iris_media_map(unsigned, IOMemoryDescriptor *memory, uint64_t length, QcomIrisBuffer **map) {
    std::lock_guard<std::recursive_mutex> guard(gDevice.lock);
    assert(memory->wired() && memory->getLength() >= length);
    ++gDevice.maps;
    *map = new QcomIrisBuffer{memory};
    return 0;
}
void iris_media_unmap(QcomIrisBuffer *map) {
    if (!map) return;
    std::lock_guard<std::recursive_mutex> guard(gDevice.lock);
    for (const Device::Slot &slot : gDevice.capture) assert(!slot.queued || slot.map != map);
    ++gDevice.unmaps;
    delete map;
}

// --- CoreVideo, as a model: a pool's surface from the pixel buffer attributes. Rows of the width's bytes at BytesPerRowAlignment, the
// luma PlaneAlignment into the surface, the chroma at the next PlaneAlignment after the luma's rows (with ExtendedPixelsBottom), and
// the surface's end ChromaSlack after the chroma's last row, or at IOSurfaceAllocSize if that is further. ChromaSlack is what macOS
// 27.3's CoreVideo leaves at 854x480 8-bit; tests/surface_macos_test.mm checks the real one for every size. ---
constexpr uint64_t ChromaSlack = 1792;
static Layout poolLayout(const uint8_t *plist, uint32_t size) {
    BplistView view;
    assert(view.init(plist, size));
    int64_t width = 0, height = 0, rowAlign = 16, planeAlign = 16, bottom = 0, allocSize = 0, format = 0;
    view.forEachDict(view.top, [&](const char *key, uint64_t at) {
        if (!strcmp(key, "Width")) view.readInt64(at, width);
        else if (!strcmp(key, "Height")) view.readInt64(at, height);
        else if (!strcmp(key, "BytesPerRowAlignment")) view.readInt64(at, rowAlign);
        else if (!strcmp(key, "PlaneAlignment")) view.readInt64(at, planeAlign);
        else if (!strcmp(key, "ExtendedPixelsBottom")) view.readInt64(at, bottom);
        else if (!strcmp(key, "PixelFormatType")) view.forEachArray(at, [&](uint32_t, uint64_t item) { view.readInt64(item, format); });
        else if (!strcmp(key, "IOSurfaceProperties"))
            view.forEachDict(at, [&](const char *k, uint64_t v) { if (!strcmp(k, "IOSurfaceAllocSize")) view.readInt64(v, allocSize); });
    });
    assert(width == gPicture.width && height == gPicture.height && rowAlign > 0 && planeAlign > 0);
    const bool wide = uint32_t(format) == cc("x420") || uint32_t(format) == cc("xf20");
    assert(wide == gPicture.tenBit);
    const auto align = [](uint64_t v, uint64_t to) { return (v + to - 1) / to * to; };
    Layout l = {uint32_t(format), 0, {}, align(uint64_t(width) * (wide ? 2 : 1), uint64_t(rowAlign)), uint64_t(height + bottom)};
    l.offset[0] = uint64_t(planeAlign);
    l.offset[1] = align(l.offset[0] + l.bytesPerRow * l.rows, uint64_t(planeAlign));
    l.size = l.offset[1] + l.bytesPerRow * (l.rows / 2) + ChromaSlack;
    if (uint64_t(allocSize) > l.size) l.size = uint64_t(allocSize);
    assert(l.size <= SurfaceSpan);
    return l;
}

// --- The player: a thread that answers the host, a pool of surfaces, the frames that came back. ---
using Bytes = std::vector<uint8_t>;
static void add32(Bytes &m, uint32_t v) { uint8_t b[4]; put32(b, v); m.insert(m.end(), b, b + 4); }
static void addParam(Bytes &m, const char (&key)[5], const char (&type)[5], const Bytes &value) {
    add32(m, uint32_t(16 + value.size())); add32(m, cc("para")); add32(m, cc(key)); add32(m, cc(type));
    m.insert(m.end(), value.begin(), value.end());
}
static Bytes atom(const char (&type)[5], const Bytes &body) {
    Bytes a;
    add32(a, uint32_t(8 + body.size())); add32(a, cc(type));
    a.insert(a.end(), body.begin(), body.end());
    return a;
}
static Bytes number(uint64_t v, unsigned bytes) {
    Bytes b;
    while (bytes--) b.push_back(uint8_t(v >> 8 * bytes));
    return b;
}
struct Player {
    void *host = nullptr;
    uint8_t uuid[16] = {7};
    std::mutex lock;
    std::condition_variable wake;
    std::deque<Bytes> messages;
    std::map<int64_t, int32_t> back;      // by frame, the error it was handed over with
    std::deque<uint32_t> pool, shown;
    std::map<uint32_t, int32_t> replies;  // by type, the last one's error
    unsigned hold = 3;                    // surfaces on screen, or on their way to it
    int failDbuf = -1;                    // so many Dbufs answered, then none; -1: all
    uint32_t nextSurface = 1, smallest = 1;   // surfaces below `smallest` are of a pool that is no more
    unsigned pools = 0;
    bool stop = false;
    uint64_t request = 0;
    int64_t given = 0;
    std::thread thread;

    Bytes start(uint32_t type, uint32_t flags, uint64_t id) const {
        Bytes m(HeaderBytes);
        put32(m.data(), HeaderBytes); put32(m.data() + 4, cc("vtpv")); put32(m.data() + 8, type); put32(m.data() + 12, flags);
        memcpy(m.data() + 16, uuid, 16);
        put64(m.data() + 32, id);
        return m;
    }
    void send(const Bytes &m, const uint32_t *surface = nullptr) { vt_host_message(host, m.data(), uint32_t(m.size()), surface, surface ? 1 : 0); }
    void giveBack(uint32_t id) { if (id >= smallest) pool.push_back(id); }   // the lock held
    void answer(const Bytes &m) {
        Header h;
        assert(header(m.data(), uint32_t(m.size()), h));
        Param p;
        if (h.type == cc("Dbuf")) {
            uint32_t id = 0;
            {
                std::lock_guard<std::mutex> guard(lock);
                if (failDbuf && !pool.empty()) { id = pool.front(); pool.pop_front(); }
                if (failDbuf > 0) --failDbuf;
            }
            Bytes r = start(h.type, FlagGuestReply, h.request);
            addParam(r, ",err", "=s32", number(id ? 0 : uint32_t(-1), 4));
            Bytes name(16);
            put32(name.data(), id);
            addParam(r, ",uui", "=uui", name);
            send(r, id ? &id : nullptr);
        } else if (h.type == cc("Dfub")) {
            std::lock_guard<std::mutex> guard(lock);
            assert(param(m.data(), uint32_t(m.size()), cc(",uu+"), p));
            for (uint32_t at = 0; at < p.size; at += 16) giveBack(be32(p.value + at));
        } else if (h.type == cc("Dpba")) {
            // A pool made from these attributes, the old one gone as its surfaces come back.
            assert(param(m.data(), uint32_t(m.size()), cc(",pba"), p));
            const Layout layout = poolLayout(p.value, p.size);
            std::lock_guard<std::recursive_mutex> memory(gMemoryLock);
            std::lock_guard<std::mutex> guard(lock);
            pool.clear();
            smallest = nextSurface;
            for (uint32_t i = 0; i < 12; ++i, ++nextSurface) {
                assert(nextSurface < Surfaces);
                gLayout[nextSurface] = layout;
                pool.push_back(nextSurface);
            }
            ++pools;
        } else if (h.type == cc("Demt")) {
            int64_t frame = -1;
            int32_t error = 0;
            assert(paramS64(m.data(), uint32_t(m.size()), cc(",frm"), frame));
            paramS32(m.data(), uint32_t(m.size()), cc(",err"), error);
            {
                std::lock_guard<std::mutex> guard(lock);
                assert(back.emplace(frame, error).second);   // each frame once
                if (param(m.data(), uint32_t(m.size()), cc(",uui"), p)) shown.push_back(be32(p.value));
                while (shown.size() > hold) { giveBack(shown.front()); shown.pop_front(); }
            }
            wake.notify_all();
            send(start(h.type, FlagGuestReply, h.request));
        } else if (h.flags & FlagReply) {
            int32_t error = 0;
            paramS32(m.data(), uint32_t(m.size()), cc(",err"), error);
            std::lock_guard<std::mutex> guard(lock);
            replies[h.type] = error;
            wake.notify_all();
        }
    }
    void run() {
        for (;;) {
            Bytes m;
            {
                std::unique_lock<std::mutex> guard(lock);
                wake.wait(guard, [&] { return stop || !messages.empty(); });
                if (messages.empty()) return;
                m = messages.front();
                messages.pop_front();
            }
            answer(m);
        }
    }
    static bool take(void *self, const uint8_t *bytes, uint32_t size) {
        Player *p = static_cast<Player *>(self);
        std::lock_guard<std::mutex> guard(p->lock);
        p->messages.emplace_back(bytes, bytes + size);
        p->wake.notify_all();
        return true;
    }
    int32_t ask(const Bytes &m, uint32_t type) {
        { std::lock_guard<std::mutex> guard(lock); replies.erase(type); }
        send(m);
        std::unique_lock<std::mutex> guard(lock);
        assert(wake.wait_for(guard, std::chrono::seconds(10), [&] { return replies.count(type) != 0; }));
        return replies[type];
    }
    // A VP9 stream of gPicture's size; a 10-bit one is profile 2 (vpcC).
    Player() {
        {
            std::lock_guard<std::recursive_mutex> guard(gDevice.lock);
            gDevice.decoded.clear();
            gDevice.maps = gDevice.unmaps = gDevice.intoPlayer = 0;
        }
        {
            std::lock_guard<std::recursive_mutex> guard(gMemoryLock);
            for (uint32_t i = 0; i < Surfaces; ++i) { gMemory[i] = i + 1; gLayout[i] = {}; }
            gLookedUp.clear();
        }
        host = vt_host_client_open(this, take, &gPlayer, 1);
        thread = std::thread([this] { run(); });
        Bytes m = start(cc("+dec"), FlagRequest, ++request);
        addParam(m, ",cod", "=s32", number(cc("vp09"), 4));
        assert(!ask(m, cc("+dec")));
        Bytes description(86);
        put32(description.data() + 4, cc("vp09"));
        description[32] = uint8_t(gPicture.width >> 8); description[33] = uint8_t(gPicture.width);
        description[34] = uint8_t(gPicture.height >> 8); description[35] = uint8_t(gPicture.height);
        if (gPicture.tenBit) {
            const Bytes a = atom("vpcC", {1, 0, 0, 0, 2, 31, 0xa2, 1, 1, 1, 0, 0});
            description.insert(description.end(), a.begin(), a.end());
        }
        put32(description.data(), uint32_t(description.size()));
        m = start(cc("dsta"), FlagRequest, ++request);
        addParam(m, ",fds", "=fds", description);
        assert(!ask(m, cc("dsta")));
    }
    int64_t give(bool key) {
        Bytes m = start(cc("dfrm"), FlagRequest, ++request);
        addParam(m, ",frm", "=s64", number(uint64_t(++given), 8));
        addParam(m, ",dfl", "=u32", number(1, 4));
        addParam(m, ",sbf", "=sbf", atom("sbuf", atom("sdat", {uint8_t(key ? 0x82 : 0x86), 0x49, 0x83, 0x42, 0})));
        send(m);
        settle(3);
        return given;
    }
    void settle(size_t out = 0) {
        std::unique_lock<std::mutex> guard(lock);
        if (wake.wait_for(guard, std::chrono::seconds(10), [&] { return size_t(given) - back.size() <= out; })) return;
        fprintf(stderr, "given %lld back %zu, error stage %u value %d\n", (long long)given, back.size(), vt_host_error_stage, vt_host_error_value);
        assert(false);
    }
    Session *session() { return static_cast<Client *>(host)->sessions; }
    void end() {
        ask(start(cc("dinv"), FlagRequest, ++request), cc("dinv"));
        assert(!session()->open && !wiredPages() && gDevice.maps == gDevice.unmaps);
        vt_host_client_close(host);
        { std::lock_guard<std::mutex> guard(lock); stop = true; }
        wake.notify_all();
        thread.join();
        for (const auto &page : gDeviceHas) assert(!page.second);
    }
    int32_t of(int64_t frame) { std::lock_guard<std::mutex> guard(lock); return back.at(frame); }
};

// --- The attributes asked for (VtSurface.h), against numbers worked out by hand: the device's buffer from IrisBuffers.c
// iris_yuv_buffer_size_nv12/_p010, CoreVideo's surface from macOS 27.3's at 854x480 (tests/surface_macos_test.mm). ---
static void testSurfaceAttributes() {
    assert(pictureAllocation(854, 480, false) == 647168u);                    // 896 x 720 is 157 pages and 2048 bytes
    assert(pictureAllocation(1920, 1080, false) == 1920u * 1088u * 3u / 2u);   // whole pages as it is
    assert(pictureAllocation(3840, 2160, true) == 7680u * 2176u * 3u / 2u);
    assert(pictureAllocation(854, 480, true) == 1290240u);                     // rows of 1792 bytes, 315 pages
    // The luma a page into the surface: what CoreVideo allocates by itself, 256 bytes short of the device's buffer, and what it is
    // asked for.
    const SurfaceLayout own = {0x100000000, 651008, {4096, 4096 + 896 * 480}, {896, 896}};
    assert(!deviceLayout(own, 896, 480, 647168));
    SurfaceLayout asked = own;
    asked.size = 647168 + 4096;
    assert(deviceLayout(asked, 896, 480, 647168) && !deviceLayout(asked, 896, 512, 647168) && !deviceLayout(asked, 1024, 480, 647168));
    asked.base += 2048;
    assert(!deviceLayout(asked, 896, 480, 647168));

    const auto written = [](const SurfaceWish &wish) {
        Plist *p = new Plist();
        std::vector<uint8_t> out(1024);   // pixelBufferAttributes' message, which the header shares
        out.resize(p->write(surfaceAttributes(*p, wish), out.data(), uint32_t(out.size()) - 128));
        delete p;
        assert(out.size() > 8 && !memcmp(out.data(), "bplist00", 8));
        return out;
    };
    const auto integer = [](const std::vector<uint8_t> &plist, const char *dict, const char *name) {
        BplistView view;
        assert(view.init(plist.data(), uint32_t(plist.size())));
        uint64_t in = view.top;
        int64_t value = -1;
        if (dict) view.forEachDict(view.top, [&](const char *key, uint64_t at) { if (!strcmp(key, dict)) in = at; });
        view.forEachDict(in, [&](const char *key, uint64_t at) { if (!strcmp(key, name)) assert(view.readInt64(at, value)); });
        return value;
    };
    // The longest one fits its message.
    const auto direct = written({854, 470, 10, cc("xf20"), true, true, "SMPTE_240M_1995", "ITU_R_709_2", "SMPTE_ST_2084_PQ", 0});
    assert(integer(direct, "IOSurfaceProperties", "IOSurfaceAllocSize") == 1290240 + 4096);
    assert(integer(direct, nullptr, "BytesPerRowAlignment") == 256 && integer(direct, nullptr, "PlaneAlignment") == 4096);
    assert(integer(direct, nullptr, "ExtendedPixelsBottom") == 10 && integer(direct, nullptr, "Height") == 470);
    // vt-direct=0: the pixel buffers are copied into whatever their layout.
    const auto copied = written({854, 480, 0, cc("420v"), false, false, nullptr, nullptr, nullptr, 0});
    assert(integer(copied, "IOSurfaceProperties", "IOSurfaceAllocSize") == -1 && integer(copied, nullptr, "PlaneAlignment") == 256);
    assert(integer(copied, nullptr, "BytesPerRowAlignment") == 128 && integer(copied, nullptr, "ExtendedPixelsBottom") == -1);
    // The device's buffer as it reports it, where that is more than the formula's (whole pages); a smaller report changes nothing.
    assert(surfaceAllocation({854, 480, 0, cc("420v"), false, true, nullptr, nullptr, nullptr, 647168 + 4096}) == 647168 + 8192);
    assert(surfaceAllocation({854, 480, 0, cc("420v"), false, true, nullptr, nullptr, nullptr, 647168 + 1}) == 647168 + 8192);
    assert(surfaceAllocation({854, 480, 0, cc("420v"), false, true, nullptr, nullptr, nullptr, 4096}) == 647168 + 4096);
    assert(!surfaceAllocation({854, 480, 0, cc("420v"), false, false, nullptr, nullptr, nullptr, 647168 + 4096}));
}

// --- The pool's surfaces as the device's CAPTURE buffers ---
static void testDecoderSurfaces() {
    // At 854x480 CoreVideo by itself ends an 8-bit surface short of the device's buffer and lays a 10-bit one out in rows of other
    // than the device's 256 bytes; at 426x240 the 10-bit rows too. Every picture decoded straight into the player's surface.
    for (const bool tenBit : {false, true})
        for (const Picture size : {Picture{854, 480, tenBit}, Picture{426, 240, tenBit}, Picture{1920, 1080, tenBit}, Picture{3840, 2160, tenBit}}) {
            gPicture = size;
            const uint32_t copied = vt_host_frames_copied;
            Player p;
            p.give(true);
            for (int i = 0; i < 30; ++i) p.give(false);
            p.settle();
            for (int64_t f = 1; f <= p.given; ++f) assert(!p.of(f));
            if (!p.session()->direct)
                fprintf(stderr, "%ux%u %s: the pool's surfaces are not the device's buffers\n", size.width, size.height, tenBit ? "10-bit" : "8-bit");
            assert(p.session()->direct && vt_host_frames_copied == copied && gDevice.intoPlayer == uint32_t(p.given) && p.pools == 1);
            p.end();
        }
    // A firmware whose CAPTURE buffer is a page more than the formula's: the pixel buffers are asked for again once the capture setup
    // has the device's size, and that pool's surfaces hold it.
    for (const bool tenBit : {false, true}) {
        gPicture = {854, 480, tenBit};
        gFirmwareExtra = 4096;
        const uint32_t copied = vt_host_frames_copied;
        Player p;
        p.give(true);
        for (int i = 0; i < 30; ++i) p.give(false);
        p.settle();
        for (int64_t f = 1; f <= p.given; ++f) assert(!p.of(f));
        assert(p.session()->direct && vt_host_frames_copied == copied && gDevice.intoPlayer == uint32_t(p.given) && p.pools == 2);
        p.end();
        gFirmwareExtra = 0;
    }
    // A pool that gives out before every slot has a surface: the session decodes into buffers of its own, and each picture it hands over
    // in a pixel buffer is copied and counted.
    {
        gPicture = {854, 480, false};
        Player p;
        p.failDbuf = 3;
        p.give(true);
        p.settle();
        { std::lock_guard<std::mutex> guard(p.lock); p.failDbuf = -1; }
        const uint32_t copied = vt_host_frames_copied;
        for (int i = 0; i < 9; ++i) p.give(false);
        p.settle();
        assert(!p.session()->direct && !gDevice.intoPlayer && vt_host_frames_copied - copied == 9);
        p.end();
    }
}

int main() {
    testSurfaceAttributes();
    testDecoderSurfaces();
    puts("vt_host_host_test: PASS");
}
