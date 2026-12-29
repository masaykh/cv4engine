// Cv4SaveLoad.cpp — savefile loader. Implements FDataStreamBase with a
// file backend and a zlib-decompression wrapper, then drives the full
// load sequence: header → InitCore → reset → CvGame::read → CvMap::read
// → CvTeam::read × N → CvPlayer::read × N → readStatistics.
//
// zlib comes with the game (zlib1.dll) and is looked up at run time.

#include "Cv4DllProc.h"
#include "Cv4SaveLoad.h"
#include "FDataStreamBase.h"      // from the SDK; no virtual destructor, the slots count from Rewind

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>


// Lightweight SEH filter — log code + address, return EXECUTE_HANDLER so
// we can fall back to manual game-start cleanly. Pass STATUS_BREAKPOINT
// through so cdb keeps working.
static int saveload_seh_filter(LPEXCEPTION_POINTERS ep, const char* tag) {
    DWORD code = ep ? ep->ExceptionRecord->ExceptionCode : 0;
    if (code == 0x80000003 || code == 0x80000004 || code == 0x40010005) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    void* addr = ep ? ep->ExceptionRecord->ExceptionAddress : 0;
    fprintf(stderr, "Cv4SaveLoad SEH [%s]: exception 0x%08lx at %p\n", tag, code, addr);
    if (code == 0xc0000005 && ep && ep->ExceptionRecord->NumberParameters >= 2) {
        ULONG_PTR op = ep->ExceptionRecord->ExceptionInformation[0];
        ULONG_PTR fa = ep->ExceptionRecord->ExceptionInformation[1];
        fprintf(stderr, "Cv4SaveLoad SEH [%s]: AV %s @ 0x%p\n",
                tag, op == 0 ? "READ" : op == 1 ? "WRITE" : "EXEC", (void*)fa);
    }
    fflush(stderr);
    return EXCEPTION_EXECUTE_HANDLER;
}

// Plain-C-ish wrapper around a 1-ptr-arg thiscall member function, with
// SEH guarding. Lives outside any C++ scope that would force unwinding,
// so __try is allowed. Returns 1 on success, 0 if SEH'd.
static int seh_call_member_1p(void* this_, void* fn, void* arg, const char* tag) {
    int ok = 1;
    __try {
        struct StubObj {};
        typedef void (StubObj::*mfp_t)(void*);
        union { void* raw; mfp_t m; } u; u.raw = fn;
        StubObj* obj = (StubObj*)this_;
        (obj->*(u.m))(arg);
    } __except (saveload_seh_filter(GetExceptionInformation(), tag)) {
        fprintf(stderr, "Cv4SaveLoad: %s SEH'd\n", tag);
        ok = 0;
    }
    return ok;
}

// 0-arg variant — same SEH discipline, used for setupGraphical().
static int seh_call_member_0p(void* this_, void* fn, const char* tag) {
    int ok = 1;
    __try {
        struct StubObj {};
        typedef void (StubObj::*mfp_t)();
        union { void* raw; mfp_t m; } u; u.raw = fn;
        StubObj* obj = (StubObj*)this_;
        (obj->*(u.m))();
    } __except (saveload_seh_filter(GetExceptionInformation(), tag)) {
        ok = 0;
    }
    return ok;
}

// CvGame::setActivePlayer specialized helper — takes (PlayerTypes, bool).
static int seh_call_set_active_player(void* this_, void* fn, int player_id) {
    int ok = 1;
    __try {
        struct StubObj {};
        typedef void (StubObj::*mfp_t)(int, bool);
        union { void* raw; mfp_t m; } u; u.raw = fn;
        StubObj* obj = (StubObj*)this_;
        (obj->*(u.m))(player_id, false);
    } __except (saveload_seh_filter(GetExceptionInformation(), "CvGame::setActivePlayer")) {
        ok = 0;
    }
    return ok;
}

namespace cv4 {

typedef unsigned char byte;
typedef wchar_t       wchar;

namespace {

// ─── Generic Read/Write delegating impl ───────────────────────────────────
// Both FFileStream and FDecompressStream share the trivial read/write
// boilerplate; only the byte-source differs. read_bytes is a pure virtual
// hook that concrete subclasses override. SINGLE inheritance from
// FDataStreamBase only — adding a second base broke vtable offset
// adjustment when the DLL called our methods through the FDataStreamBase
// pointer, producing AVs deep inside MSVCR71's fread.
class FDataStreamReadOnly : public FDataStreamBase {
public:
    virtual int read_bytes(void* dst, int n) = 0;  // implemented by FFileStream / FDecompressStream
    // Cursor — concrete subclasses override. All cursor calls log when the
    // global trace flag is on so we can detect SetPosition / GetPosition /
    // CopyToMem usage during CvGame::read (these would silently corrupt
    // alignment if the DLL calls them and we no-op).
    virtual void Rewind() {
        if (trace_reads()) fprintf(stderr, "  [cursor] Rewind() at bc=%lu\n", bc_for_log());
    }
    virtual bool AtEnd() {
        if (trace_reads()) fprintf(stderr, "  [cursor] AtEnd() at bc=%lu\n", bc_for_log());
        return false;
    }
    virtual void FastFwd() {
        if (trace_reads()) fprintf(stderr, "  [cursor] FastFwd() at bc=%lu\n", bc_for_log());
    }
    virtual unsigned int GetPosition() const {
        if (trace_reads()) fprintf(stderr, "  [cursor] GetPosition() at bc=?\n");
        return 0;
    }
    virtual void SetPosition(unsigned int p) {
        if (trace_reads()) fprintf(stderr, "  [cursor] SetPosition(%u) at bc=%lu\n", p, bc_for_log());
    }
    virtual void Truncate() {
        if (trace_reads()) fprintf(stderr, "  [cursor] Truncate() at bc=%lu\n", bc_for_log());
    }
    virtual void Flush() {
        if (trace_reads()) fprintf(stderr, "  [cursor] Flush() at bc=%lu\n", bc_for_log());
    }
    virtual unsigned int GetEOF() const {
        if (trace_reads()) fprintf(stderr, "  [cursor] GetEOF() at bc=?\n");
        return 0;
    }
    virtual unsigned int GetSizeLeft() const {
        if (trace_reads()) fprintf(stderr, "  [cursor] GetSizeLeft() at bc=?\n");
        return 0;
    }
    virtual void CopyToMem(void* m) {
        if (trace_reads()) fprintf(stderr, "  [cursor] CopyToMem(%p) at bc=%lu\n", m, bc_for_log());
    }

    // Write — never used during load; provide no-ops to satisfy pure
    // virtuals.
    virtual unsigned int WriteString(const wchar*) { return 0; }
    virtual unsigned int WriteString(const char*) { return 0; }
    virtual unsigned int WriteString(const std::string&) { return 0; }
    virtual unsigned int WriteString(const std::wstring&) { return 0; }
    virtual unsigned int WriteString(int, std::string[]) { return 0; }
    virtual unsigned int WriteString(int, std::wstring[]) { return 0; }
    virtual void Write(char) {}
    virtual void Write(byte) {}
    virtual void Write(int, const char[]) {}
    virtual void Write(int, const byte[]) {}
    virtual void Write(bool) {}
    virtual void Write(int, const bool[]) {}
    virtual void Write(short) {}
    virtual void Write(unsigned short) {}
    virtual void Write(int, const short[]) {}
    virtual void Write(int, const unsigned short[]) {}
    virtual void Write(int) {}
    virtual void Write(unsigned int) {}
    virtual void Write(int, const int[]) {}
    virtual void Write(int, const unsigned int[]) {}
    virtual void Write(long) {}
    virtual void Write(unsigned long) {}
    virtual void Write(int, const long[]) {}
    virtual void Write(int, const unsigned long[]) {}
    virtual void Write(float) {}
    virtual void Write(int, const float[]) {}
    virtual void Write(double) {}
    virtual void Write(int, const double[]) {}

    // Civ4's savefile string format: prefix int32 length, then `length`
    // (or 2*length for wide) bytes. 0xFFFFFFFF is the "null string"
    // sentinel — treat as empty. Anything over kMaxStringLen is not a real
    // string but stream drift: mark the stream failed so the loader stops,
    // rather than carrying on from a misaligned position.
    enum { kMaxStringLen = 16 * 1024 * 1024 };
    unsigned int read_string_len() {
        unsigned int len = 0;
        read_bytes(&len, 4);
        if (len == 0xFFFFFFFF) return 0;
        if (len > (unsigned int)kMaxStringLen) {
            fprintf(stderr, "Cv4SaveLoad: implausible string length %u at bc=%lu\n",
                    len, bc_for_log());
            m_failed = true;
            return 0;
        }
        return len;
    }
    // Sticky failure flag: set by any short read or implausible string. The
    // DLL's read() methods return void, so this is the only way to learn
    // that a truncated or misaligned save was read.
    FDataStreamReadOnly() : m_failed(false) {}
    bool failed() const { return m_failed; }
    // Called by read_bytes implementations: zero-fills what could not be read
    // so the DLL never consumes uninitialised memory as counts or indices.
    int finish_read(void* dst, int got, int n) {
        if (got < n) {
            if (!m_failed)
                fprintf(stderr, "Cv4SaveLoad: short read %d/%d at bc=%lu\n",
                        got, n, bc_for_log());
            m_failed = true;
            memset((char*)dst + got, 0, (size_t)(n - got));
        }
        return got;
    }
    bool m_failed;
    virtual unsigned int ReadString(char* dst) {
        log_first("ReadString(char*)", 0);
        unsigned int len = read_string_len();
        if (len) read_bytes(dst, (int)len);
        if (dst) dst[len] = 0;
        return len;
    }
    virtual unsigned int ReadString(wchar* dst) {
        log_first("ReadString(wchar*)", 0);
        unsigned int len = read_string_len();
        if (len) read_bytes(dst, (int)(len * 2));
        if (dst) dst[len] = 0;
        return len;
    }
    virtual unsigned int ReadString(std::string& s) {
        unsigned int len = read_string_len();
        log_first_str("ReadString(string)", len);
        if (len) {
            char* buf = (char*)malloc(len + 1);
            read_bytes(buf, (int)len);
            buf[len] = 0;
            s.assign(buf, len);
            free(buf);
        } else { s.clear(); }
        return len;
    }
    virtual unsigned int ReadString(std::wstring& s) {
        unsigned int len = read_string_len();
        log_first_str("ReadString(wstring)", len);
        if (len) {
            wchar* buf = (wchar*)malloc((len + 1) * 2);
            read_bytes(buf, (int)(len * 2));
            buf[len] = 0;
            s.assign(buf, len);
            free(buf);
        } else { s.clear(); }
        return len;
    }
    virtual unsigned int ReadString(int n, std::string vals[]) {
        unsigned int total = 0;
        for (int i = 0; i < n; ++i) total += ReadString(vals[i]);
        return total;
    }
    virtual unsigned int ReadString(int n, std::wstring vals[]) {
        unsigned int total = 0;
        for (int i = 0; i < n; ++i) total += ReadString(vals[i]);
        return total;
    }
    virtual char* ReadString() {
        unsigned int len = read_string_len();
        char* buf = (char*)malloc(len + 1);
        if (len) read_bytes(buf, (int)len);
        buf[len] = 0;
        return buf;
    }
    virtual wchar* ReadWideString() {
        unsigned int len = read_string_len();
        wchar* buf = (wchar*)malloc((len + 1) * 2);
        if (len) read_bytes(buf, (int)(len * 2));
        buf[len] = 0;
        return buf;
    }
    // Per-method counters so we can verify vtable order is correct. The
    // first 30 reads in CvGame::read should be `Read(int*)`/`Read(uint*)`
    // for various counters; if the FIRST call is ReadString or some
    // weird type, the vtable is misaligned.
    //
    // When `s_trace_reads` is true (set externally during a single
    // member call like CvGame::read), every Read call is logged with
    // type, byte count, and current bytes-consumed offset. The first
    // 4 bytes of the read are also dumped so we can spot drift.
    static bool& trace_reads() { static bool v = false; return v; }
    static unsigned long& trace_bc_lo() { static unsigned long v = 0; return v; }
    static unsigned long& trace_bc_hi() { static unsigned long v = 0xFFFFFFFFu; return v; }
    void log_first(const char* tag, int sz_bytes) {
        if (!trace_reads()) return;
        unsigned long bc = bc_for_log();
        if (bc < trace_bc_lo() || bc > trace_bc_hi()) return;
        fprintf(stderr, "  rd[%lu] %s sz=%d\n", bc, tag, sz_bytes);
    }
    void log_first_str(const char* tag, unsigned int len) {
        if (!trace_reads()) return;
        unsigned long bc = bc_for_log();
        if (bc < trace_bc_lo() || bc > trace_bc_hi()) return;
        fprintf(stderr, "  rd[%lu] %s len=%u\n", bc, tag, len);
    }
    /* Suffix value to the just-logged int read. Helpful for spotting drift:
     * a sudden 7-digit or 9-digit "size" value when source expected single
     * digits flags the byte position where realignment is broken. */
    void log_val(int v) {
        if (!trace_reads()) return;
        unsigned long bc = bc_for_log();
        if (bc < trace_bc_lo() || bc > trace_bc_hi()) return;
        fprintf(stderr, "    val=%d (0x%x)\n", v, (unsigned)v);
    }

    // (Earlier sessions had a `player_resync_armed`/`player_resync_count`
    // hack here for an alleged 4-byte CvPlayer::read drift. Turned out to
    // be a side-effect of MAX_PLAYERS=18 instead of 19 — once that was
    // fixed, the resync never fires, so it's been removed.)
    // Concrete subclasses override to expose their bytes_consumed counter.
    virtual unsigned long bc_for_log() const { return 0; }
    virtual void Read(char* v)               { log_first("Read(char*)", 1); read_bytes(v, 1); }
    virtual void Read(byte* v)               { log_first("Read(byte*)", 1); read_bytes(v, 1); }
    virtual void Read(int n, char vs[])      { log_first("Read(N,char[])", n); if (n > 0) read_bytes(vs, n); }
    virtual void Read(int n, byte vs[])      { log_first("Read(N,byte[])", n); if (n > 0) read_bytes(vs, n); }
    virtual void Read(bool* v)               { log_first("Read(bool*)", 1); read_bytes(v, 1); }
    virtual void Read(int n, bool vs[])      { log_first("Read(N,bool[])", n); if (n > 0) read_bytes(vs, n); }
    virtual void Read(short* v)              { log_first("Read(short*)", 2); read_bytes(v, 2); }
    virtual void Read(unsigned short* v)     { log_first("Read(ushort*)", 2); read_bytes(v, 2); }
    virtual void Read(int n, short vs[])     { log_first("Read(N,short[])", n); if (n > 0) read_bytes(vs, n * 2); }
    virtual void Read(int n, unsigned short vs[]) { log_first("Read(N,ushort[])", n); if (n > 0) read_bytes(vs, n * 2); }
    virtual void Read(int* v)                { log_first("Read(int*)", 4); read_bytes(v, 4); log_val(*v); }
    virtual void Read(unsigned int* v)       { log_first("Read(uint*)", 4); read_bytes(v, 4); log_val((int)*v); }
    virtual void Read(int n, int vs[])       { log_first("Read(N,int[])", n); if (n > 0) read_bytes(vs, n * 4); }
    virtual void Read(int n, unsigned int vs[]) { log_first("Read(N,uint[])", n); if (n > 0) read_bytes(vs, n * 4); }
    virtual void Read(long* v)               { log_first("Read(long*)", 4); read_bytes(v, 4); }
    virtual void Read(unsigned long* v)      { log_first("Read(ulong*)", 4); read_bytes(v, 4); }
    virtual void Read(int n, long vs[])      { log_first("Read(N,long[])", n); if (n > 0) read_bytes(vs, n * 4); }
    virtual void Read(int n, unsigned long vs[]) { log_first("Read(N,ulong[])", n); if (n > 0) read_bytes(vs, n * 4); }
    virtual void Read(float* v)              { log_first("Read(float*)", 4); read_bytes(v, 4); }
    virtual void Read(int n, float vs[])     { log_first("Read(N,float[])", n); if (n > 0) read_bytes(vs, n * 4); }
    virtual void Read(double* v)             { log_first("Read(double*)", 8); read_bytes(v, 8); }
    virtual void Read(int n, double vs[])    { log_first("Read(N,double[])", n); if (n > 0) read_bytes(vs, n * 8); }
};

// ─── Concrete: file-backed stream ────────────────────────────────────────
class FFileStream : public FDataStreamReadOnly {
public:
    FFileStream(FILE* f, long start, long end)
        : m_file(f), m_start(start), m_end(end), m_log_reads(false) {
        fseek(m_file, m_start, SEEK_SET);
    }

    virtual ~FFileStream() {}
    void enable_read_logging(bool on) { m_log_reads = on; }
    virtual int read_bytes(void* dst, int n) {
        long pos_before = ftell(m_file);
        int rd = (int)fread(dst, 1, (size_t)n, m_file);
        if (m_log_reads) {
            unsigned int sample = 0;
            if (rd >= 4) sample = *(unsigned int*)dst;
            else if (rd >= 1) sample = *(unsigned char*)dst;
            fprintf(stderr, "  fread @0x%lx: %d/%d bytes (sample=0x%x)\n",
                    pos_before, rd, n, sample);
        }
        return finish_read(dst, rd, n);
    }
    virtual void Rewind() { fseek(m_file, m_start, SEEK_SET); }
    virtual bool AtEnd() { return ftell(m_file) >= m_end; }
    virtual void FastFwd() { fseek(m_file, m_end, SEEK_SET); }
    virtual unsigned int GetPosition() const { return (unsigned int)(ftell(m_file) - m_start); }
    virtual void SetPosition(unsigned int p) { fseek(m_file, m_start + (long)p, SEEK_SET); }
    virtual unsigned int GetEOF() const { return (unsigned int)(m_end - m_start); }
    virtual unsigned int GetSizeLeft() const {
        long pos = ftell(m_file);
        return (pos < m_end) ? (unsigned int)(m_end - pos) : 0;
    }
private:
    FILE* m_file;
    long  m_start;
    long  m_end;
    bool  m_log_reads;
};

// ─── Runtime-resolved zlib (from BTS's zlib1.dll) ────────────────────────
// We declare the parts of z_stream we touch + the entry points we call,
// then resolve from the loaded module at first use.

#pragma pack(push, 4)
struct z_stream_s {
    const unsigned char* next_in;   // +0x00
    unsigned int  avail_in;         // +0x04
    unsigned long total_in;         // +0x08
    unsigned char* next_out;        // +0x0c
    unsigned int  avail_out;        // +0x10
    unsigned long total_out;        // +0x14
    const char*   msg;              // +0x18
    void*         state;            // +0x1c
    void*         zalloc;           // +0x20
    void*         zfree;            // +0x24
    void*         opaque;           // +0x28
    int           data_type;        // +0x2c
    unsigned long adler;            // +0x30
    unsigned long reserved;         // +0x34
};
#pragma pack(pop)

typedef int (__cdecl *fn_inflateInit_t)(z_stream_s*, const char*, int);
typedef int (__cdecl *fn_inflate_t)(z_stream_s*, int);
typedef int (__cdecl *fn_inflateEnd_t)(z_stream_s*);
typedef int (__cdecl *fn_inflateReset_t)(z_stream_s*);
typedef const char* (__cdecl *fn_zlibVersion_t)();

static fn_inflateInit_t  fn_inflateInit_  = 0;  // note: `inflateInit_` is the actual export
static fn_inflate_t      fn_inflate       = 0;
static fn_inflateEnd_t   fn_inflateEnd    = 0;
static fn_inflateReset_t fn_inflateReset  = 0;
static fn_zlibVersion_t  fn_zlibVersion   = 0;

static int zlib_resolve() {
    if (fn_inflate) return 1;
    HMODULE z = GetModuleHandleA("zlib1.dll");
    if (!z) z = LoadLibraryA("zlib1.dll");
    if (!z) {
        fprintf(stderr, "Cv4SaveLoad: zlib1.dll not loadable\n");
        return 0;
    }
    fn_inflateInit_ = (fn_inflateInit_t) cv4::proc(z, "inflateInit_");
    fn_inflate      = (fn_inflate_t)     cv4::proc(z, "inflate");
    fn_inflateEnd   = (fn_inflateEnd_t)  cv4::proc(z, "inflateEnd");
    fn_inflateReset = (fn_inflateReset_t)cv4::proc(z, "inflateReset");
    fn_zlibVersion  = (fn_zlibVersion_t) cv4::proc(z, "zlibVersion");
    fprintf(stderr, "Cv4SaveLoad: zlib %s (Init=%p inflate=%p End=%p)\n",
            fn_zlibVersion ? fn_zlibVersion() : "?",
            fn_inflateInit_, fn_inflate, fn_inflateEnd);
    return fn_inflateInit_ && fn_inflate && fn_inflateEnd;
}

// zlib block size used by Civ4 saves. The savefile's compressed payload
// is a sequence of length-prefixed blocks of this size (last may be smaller).
static const int kCiv4BlockSize = 64 * 1024;

// ─── Concrete: zlib decompression stream over a base stream ──────────────
class FDecompressStream : public FDataStreamReadOnly {
public:
    explicit FDecompressStream(FDataStreamReadOnly* base) : m_base(base), m_in_pos(0), m_in_end(0), m_out_pos(0), m_out_end(0), m_ret(0), m_consumed(0) {
        memset(&m_zs, 0, sizeof(m_zs));
        // Pass version and stream size as inflateInit_ would expect.
        const char* ver = fn_zlibVersion ? fn_zlibVersion() : "1.2.3";
        int rc = fn_inflateInit_(&m_zs, ver, (int)sizeof(m_zs));
        if (rc != 0) {
            fprintf(stderr, "Cv4SaveLoad: inflateInit_ rc=%d msg=%s\n", rc, m_zs.msg ? m_zs.msg : "");
        }
        m_in_buf  = (unsigned char*)malloc(kCiv4BlockSize);
        m_out_buf = (unsigned char*)malloc(kCiv4BlockSize);
    }
    virtual ~FDecompressStream() {
        if (fn_inflateEnd) fn_inflateEnd(&m_zs);
        free(m_in_buf);
        free(m_out_buf);
    }

    virtual int read_bytes(void* dst, int n) {
        unsigned char* d = (unsigned char*)dst;
        int got = 0;
        while (got < n) {
            if (m_out_pos >= m_out_end) {
                refill();
                if (m_out_pos >= m_out_end) break;  // EOF
            }
            int chunk = m_out_end - m_out_pos;
            int want  = n - got;
            int take  = chunk < want ? chunk : want;
            memcpy(d + got, m_out_buf + m_out_pos, take);
            m_out_pos += take;
            got       += take;
        }
        m_consumed += got;
        return finish_read(dst, got, n);
    }

    bool is_eof() const { return m_ret != 0 && m_out_pos >= m_out_end; }
    unsigned long total_out() const { return m_zs.total_out; }
    unsigned long bytes_consumed() const { return m_consumed; }
    virtual unsigned long bc_for_log() const { return m_consumed; }
    // Peek the next N bytes without consuming them, by ensuring the buffer
    // has been filled and reading from m_out_buf + m_out_pos. Used purely
    // for diagnostic dumps. Returns actual bytes available (≤ n).
    int peek(unsigned char* dst, int n) {
        if (m_out_pos >= m_out_end) {
            refill();
            if (m_out_pos >= m_out_end) return 0;
        }
        int avail = m_out_end - m_out_pos;
        int take  = avail < n ? avail : n;
        memcpy(dst, m_out_buf + m_out_pos, take);
        return take;
    }

    // Skip to the first byte after the compressed part.
    bool drain() {
        while (m_ret == 0) {
            if (m_out_pos >= m_out_end) { refill(); if (m_out_pos >= m_out_end) break; }
            m_out_pos = m_out_end;
        }
        return m_ret == 1;
    }

private:
    // Civ4's compressed payload is a sequence of length-prefixed blocks:
    //   [uint32 block_size] [block_size compressed bytes] ...
    // continuing until inflate returns Z_STREAM_END.
    //
    // refill() reads one block at a time (when avail_in is exhausted) and
    // keeps inflating until either we produce some output or the zlib
    // stream ends.
    void refill() {
        m_out_pos = 0;
        m_out_end = 0;
        if (m_ret != 0) return;
        while (m_ret == 0) {
            if (m_in_pos >= m_in_end) {
                unsigned int block_size = 0;
                int got = m_base->read_bytes(&block_size, 4);
                if (got != 4) {
                    fprintf(stderr, "Cv4SaveLoad: decomp EOF total_in=%lu total_out=%lu m_ret=%d\n",
                            m_zs.total_in, m_zs.total_out, m_ret);
                    m_ret = -1;
                    return;
                }
                if (block_size == 0) {
                    // Civ4 uses block_size=0 as "end of compressed stream"
                    // marker. Inflate stayed at Z_OK with no more zlib
                    // data; treat as graceful end.
                    m_ret = 1;  // Z_STREAM_END equivalent
                    return;
                }
                if ((int)block_size > kCiv4BlockSize) {
                    fprintf(stderr, "Cv4SaveLoad: block_size %u > %d, stopping (total_out=%lu)\n",
                            block_size, kCiv4BlockSize, m_zs.total_out);
                    m_ret = -1;
                    return;
                }
                int rd = m_base->read_bytes(m_in_buf, (int)block_size);
                if (rd != (int)block_size) {
                    fprintf(stderr, "Cv4SaveLoad: short block %d/%u total_out=%lu\n",
                            rd, block_size, m_zs.total_out);
                    m_ret = -1;
                    return;
                }
                m_in_pos = 0;
                m_in_end = (int)block_size;
            }
            m_zs.next_in   = m_in_buf + m_in_pos;
            m_zs.avail_in  = (unsigned int)(m_in_end - m_in_pos);
            if (m_zs.avail_in == 0) {
                m_in_pos = m_in_end = 0;
                continue;
            }
            m_zs.next_out  = m_out_buf;
            m_zs.avail_out = (unsigned int)kCiv4BlockSize;
            int prev_ret = m_ret;
            m_ret = fn_inflate(&m_zs, 0);
            unsigned int consumed = (unsigned int)(m_in_end - m_in_pos) - m_zs.avail_in;
            m_in_pos += consumed;
            m_out_end = kCiv4BlockSize - (int)m_zs.avail_out;
            (void)prev_ret;
            if (m_ret < 0) {
                fprintf(stderr, "Cv4SaveLoad: inflate rc=%d msg=%s\n",
                        m_ret, m_zs.msg ? m_zs.msg : "");
                return;
            }
            if (m_out_end > 0) return;
        }
    }

    FDataStreamReadOnly* m_base;
    z_stream_s     m_zs;
    unsigned char* m_in_buf;
    unsigned char* m_out_buf;
    int            m_in_pos;
    int            m_in_end;
    int            m_out_pos;
    int            m_out_end;
    int            m_ret;       // last inflate() return: 0=Z_OK, 1=Z_STREAM_END, <0 error
    unsigned long  m_consumed;  // total bytes the caller has actually pulled out
};

// ─── Stub-class trick for calling exported __thiscall member functions ───
class StubObj {};
typedef void  (StubObj::*mfp_v_pStream_t)(void*);
typedef void  (StubObj::*mfp_v_2ptr_t)(void*, void*);  // for resetGame(2-arg)
typedef void  (StubObj::*mfp_v_pCore_b_b_t)(void*, bool, bool);
typedef void  (StubObj::*mfp_v_int_t)(int);
typedef void* (StubObj::*mfp_p_void_t)();

template<class FN>
inline FN cast_mfp(FARPROC raw) {
    union { FARPROC raw; FN m; } u;
    u.raw = raw;
    return u.m;
}

}  // anonymous namespace

// ─── Writing ──────────────────────────────────────────────────────────────
typedef int (__cdecl *fn_deflateInit_t)(z_stream_s*, int, const char*, int);
typedef int (__cdecl *fn_deflate_t)(z_stream_s*, int);
typedef int (__cdecl *fn_deflateEnd_t)(z_stream_s*);
static fn_deflateInit_t fn_deflateInit_ = 0;
static fn_deflate_t     fn_deflate      = 0;
static fn_deflateEnd_t  fn_deflateEnd   = 0;

// MD5 as text, from the functions Windows itself exports.
class Md5 {
public:
    Md5() {
        memset(&m_ctx, 0, sizeof m_ctx);
        HMODULE a = LoadLibraryA("advapi32.dll");
        m_init   = a ? (InitFn)  cv4::proc(a, "MD5Init")   : 0;
        m_update = a ? (UpdateFn)cv4::proc(a, "MD5Update") : 0;
        m_final  = a ? (InitFn)  cv4::proc(a, "MD5Final")  : 0;
        if (ok()) m_init(&m_ctx);
    }
    bool ok() const { return m_init && m_update && m_final; }
    void add(const void* p, size_t n) { if (ok() && n) m_update(&m_ctx, (const unsigned char*)p, (unsigned int)n); }
    std::string text() {
        std::string s;
        if (!ok()) return s;
        m_final(&m_ctx);
        for (int i = 0; i < 16; ++i) {
            char b[4]; _snprintf(b, sizeof b, "%02x", m_ctx.digest[i]); s += b;
        }
        return s;
    }
private:
    struct Ctx { unsigned long i[2], buf[4]; unsigned char in[64], digest[16]; unsigned char spare[64]; };
    typedef void (WINAPI *InitFn)(Ctx*);
    typedef void (WINAPI *UpdateFn)(Ctx*, const unsigned char*, unsigned int);
    Ctx m_ctx; InitFn m_init; UpdateFn m_update; InitFn m_final;
};

// What both write streams share. Same rule as for reading: single inheritance.
class FDataStreamWriteOnly : public FDataStreamReadOnly {
public:
    FDataStreamWriteOnly() : m_written(0) {}
    virtual void put(const void* p, size_t n) = 0;
    virtual int  read_bytes(void* dst, int n) { return finish_read(dst, 0, n); }
    virtual unsigned int GetPosition() const { return m_written; }
    unsigned long written() const { return m_written; }

    void w(const void* p, size_t n) { if (n) { put(p, n); m_written += (unsigned long)n; } }
    template<class T> void one(T v) { w(&v, sizeof v); }
    template<class T> void many(int n, const T* v) { if (n > 0) w(v, (size_t)n * sizeof(T)); }
    unsigned int str(const void* p, unsigned int len, int size) { one(len); w(p, len * size); return len; }

    virtual unsigned int WriteString(const wchar* s)        { return str(s, s ? (unsigned int)wcslen(s) : 0, 2); }
    virtual unsigned int WriteString(const char* s)         { return str(s, s ? (unsigned int)strlen(s) : 0, 1); }
    virtual unsigned int WriteString(const std::string& s)  { return str(s.data(), (unsigned int)s.size(), 1); }
    virtual unsigned int WriteString(const std::wstring& s) { return str(s.data(), (unsigned int)s.size(), 2); }
    virtual unsigned int WriteString(int n, std::string v[])  { unsigned int t = 0; for (int i = 0; i < n; ++i) t += WriteString(v[i]); return t; }
    virtual unsigned int WriteString(int n, std::wstring v[]) { unsigned int t = 0; for (int i = 0; i < n; ++i) t += WriteString(v[i]); return t; }
    virtual void Write(char v)  { one(v); }
    virtual void Write(byte v)  { one(v); }
    virtual void Write(int n, const char v[]) { many(n, v); }
    virtual void Write(int n, const byte v[]) { many(n, v); }
    virtual void Write(bool v)  { one(v); }
    virtual void Write(int n, const bool v[]) { many(n, v); }
    virtual void Write(short v) { one(v); }
    virtual void Write(unsigned short v) { one(v); }
    virtual void Write(int n, const short v[]) { many(n, v); }
    virtual void Write(int n, const unsigned short v[]) { many(n, v); }
    virtual void Write(int v)   { one(v); }
    virtual void Write(unsigned int v) { one(v); }
    virtual void Write(int n, const int v[]) { many(n, v); }
    virtual void Write(int n, const unsigned int v[]) { many(n, v); }
    virtual void Write(long v)  { one(v); }
    virtual void Write(unsigned long v) { one(v); }
    virtual void Write(int n, const long v[]) { many(n, v); }
    virtual void Write(int n, const unsigned long v[]) { many(n, v); }
    virtual void Write(float v) { one(v); }
    virtual void Write(int n, const float v[]) { many(n, v); }
    virtual void Write(double v) { one(v); }
    virtual void Write(int n, const double v[]) { many(n, v); }
private:
    unsigned long m_written;
};

class FMemStream : public FDataStreamWriteOnly {
public:
    std::string data;
    virtual void put(const void* p, size_t n) { data.append((const char*)p, n); }
};

// The mirror of FDecompressStream: [uint32 size][bytes]... [uint32 0], every
// block full but the last. Retail flushes at the end instead of finishing the
// zlib stream, and so do we.
class FCompressStream : public FDataStreamWriteOnly {
public:
    explicit FCompressStream(FILE* f) : m_f(f), m_in_n(0), m_out_n(0) {
        m_in = (unsigned char*)malloc(kCiv4BlockSize);
        m_out = (unsigned char*)malloc(kCiv4BlockSize);
        memset(&m_zs, 0, sizeof m_zs);
        if (fn_deflateInit_(&m_zs, -1, fn_zlibVersion ? fn_zlibVersion() : "1.2.3", (int)sizeof m_zs) != 0) m_failed = true;
    }
    virtual ~FCompressStream() { fn_deflateEnd(&m_zs); free(m_in); free(m_out); }
    virtual void put(const void* src, size_t n) {
        const unsigned char* p = (const unsigned char*)src;
        while (n) {
            size_t k = (size_t)(kCiv4BlockSize - m_in_n);
            if (k > n) k = n;
            memcpy(m_in + m_in_n, p, k);
            m_in_n += (int)k; p += k; n -= k;
            if (m_in_n == kCiv4BlockSize) squeeze(0);
        }
    }
    void finish() {
        squeeze(2);                          // Z_SYNC_FLUSH
        block();
        unsigned int end = 0;
        file(&end, 4);
    }
    Md5 md5;                                 // of the compressed bytes alone
private:
    void squeeze(int flush) {
        m_zs.next_in = m_in; m_zs.avail_in = (unsigned int)m_in_n;
        for (;;) {
            m_zs.next_out  = m_out + m_out_n;
            m_zs.avail_out = (unsigned int)(kCiv4BlockSize - m_out_n);
            const int rc = fn_deflate(&m_zs, flush);
            m_out_n = kCiv4BlockSize - (int)m_zs.avail_out;
            if (rc != 0 && rc != -5) { m_failed = true; break; }     // -5: nothing left to do
            if (m_zs.avail_out != 0) break;
            block();
        }
        m_in_n = 0;
    }
    void block() {
        if (!m_out_n) return;
        unsigned int n = (unsigned int)m_out_n;
        file(&n, 4); file(m_out, n);
        md5.add(m_out, n);
        m_out_n = 0;
    }
    void file(const void* p, size_t n) { if (fwrite(p, 1, n, m_f) != n) m_failed = true; }
    FILE* m_f; z_stream_s m_zs;
    unsigned char *m_in, *m_out; int m_in_n, m_out_n;
};

// What a save holds around the DLL's own data. Kept from the save that was
// loaded, so that saving again gives it back; a new game has the defaults.
struct Envelope {
    unsigned int version, unknown, tailUnknown;
    std::string mod, modMd5, lock[5], script;
    char layers[24]; unsigned char flag;
    Envelope() : version(302), unknown(0), tailUnknown(0), script("S''\np0\n."), flag(0) { memset(layers, 0, sizeof layers); }
};
static Envelope& envelope() { static Envelope e; return e; }

// ─── Public entry point ───────────────────────────────────────────────────
std::vector<MapSign>& map_signs() { static std::vector<MapSign> v; return v; }
std::string& save_script() { return envelope().script; }

SaveShape& save_shape() { static SaveShape s = { 50, 53, 64 }; return s; }

int cv4_save_savefile(HMODULE hmod, void* p_globals, const char* path, const char* mod_name)
{
    if (!hmod || !p_globals || !path || !zlib_resolve()) return 0;
    if (!fn_deflate) {
        HMODULE z = GetModuleHandleA("zlib1.dll");
        fn_deflateInit_ = (fn_deflateInit_t)cv4::proc(z, "deflateInit_");
        fn_deflateEnd   = (fn_deflateEnd_t) cv4::proc(z, "deflateEnd");
        fn_deflate      = (fn_deflate_t)    cv4::proc(z, "deflate");
        if (!fn_deflateInit_ || !fn_deflateEnd || !fn_deflate) { fn_deflate = 0; return 0; }
    }
    FARPROC pGetIC   = cv4::proc(hmod, "?getInitCore@CvGlobals@@QAEAAVCvInitCore@@XZ");
    FARPROC pICWrite = cv4::proc(hmod, "?write@CvInitCore@@UAEXPAVFDataStreamBase@@@Z");
    FARPROC pGetGame = cv4::proc(hmod, "?getGame@CvGlobals@@QAEAAVCvGameAI@@XZ");
    FARPROC pGetMap  = cv4::proc(hmod, "?getMap@CvGlobals@@QAEAAVCvMap@@XZ");
    FARPROC pMapWrite = cv4::proc(hmod, "?write@CvMap@@UAEXPAVFDataStreamBase@@@Z");
    FARPROC pTeam    = cv4::proc(hmod, "?getTeamNonInl@CvTeamAI@@SAAAV1@W4TeamTypes@@@Z");
    FARPROC pPlayer  = cv4::proc(hmod, "?getPlayerNonInl@CvPlayerAI@@SAAAV1@W4PlayerTypes@@@Z");
    FARPROC pERInst  = cv4::proc(hmod, "?getInstance@CvEventReporter@@SAAAV1@XZ");
    FARPROC pERWrite = cv4::proc(hmod, "?writeStatistics@CvEventReporter@@QAEXPAVFDataStreamBase@@@Z");
    if (!pGetIC || !pICWrite || !pGetGame || !pGetMap || !pMapWrite || !pTeam || !pPlayer || !pERInst || !pERWrite) {
        fprintf(stderr, "Cv4SaveLoad: this DLL lacks an export needed for saving\n");
        return 0;
    }
    StubObj* g = (StubObj*)p_globals;
    const DWORD t0 = GetTickCount();

    // Never touch the old file before the new one is complete.
    const std::string tmp = std::string(path) + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) { fprintf(stderr, "Cv4SaveLoad: cannot write %s\n", tmp.c_str()); return 0; }

    Envelope& e = envelope();
    if (e.mod.empty() && mod_name) e.mod = mod_name;
    FMemStream core;
    bool ok = seh_call_member_1p((g->*cast_mfp<mfp_p_void_t>(pGetIC))(), (void*)pICWrite,
                                 (FDataStreamBase*)&core, "CvInitCore::write") != 0;
    FMemStream head;
    head.Write(e.version); head.WriteString(e.mod); head.WriteString(e.modMd5); head.Write(e.unknown);
    for (int i = 0; i < 5; ++i) head.WriteString(e.lock[i]);
    head.Write((unsigned int)core.data.size());
    head.data += core.data;
    head.Write(0u);
    ok = ok && fwrite(head.data.data(), 1, head.data.size(), f) == head.data.size();

    std::string zmd5;
    unsigned long raw = 0;
    if (ok) {
        FCompressStream z(f);
        FDataStreamBase* s = &z;
        // write() follows read() in every one of these vtables; the slots of
        // read() are explained in cv4_load_savefile.
        void* game = (g->*cast_mfp<mfp_p_void_t>(pGetGame))();
        ok = seh_call_member_1p(game, (*(void***)game)[2], s, "CvGame::write")
          && seh_call_member_1p((g->*cast_mfp<mfp_p_void_t>(pGetMap))(), (void*)pMapWrite, s, "CvMap::write");
        typedef void* (__cdecl *GetFn)(int);
        for (int i = 0; ok && i <= save_shape().civs; ++i) {
            void* o = ((GetFn)pTeam)(i);
            ok = o && seh_call_member_1p(o, (*(void***)o)[34], s, "CvTeam::write");
        }
        for (int i = 0; ok && i <= save_shape().civs; ++i) {
            void* o = ((GetFn)pPlayer)(i);
            ok = o && seh_call_member_1p(o, (*(void***)o)[save_shape().playerRead + 1], s, "CvPlayer::write");
        }
        ok = ok && seh_call_member_1p(((void* (__cdecl*)())pERInst)(), (void*)pERWrite, s, "writeStatistics");
        z.finish();
        ok = ok && !z.failed() && z.md5.ok();
        zmd5 = z.md5.text();
        raw = z.written();
    }

    FMemStream tail;
    tail.WriteString(e.script);
    tail.Write(e.tailUnknown);
    const std::vector<MapSign>& signs = map_signs();
    tail.Write((unsigned int)signs.size());
    for (size_t i = 0; i < signs.size(); ++i) {
        tail.Write(signs[i].kind); tail.Write(signs[i].x); tail.Write(signs[i].y); tail.Write(signs[i].player);
        tail.WriteString(signs[i].text);
    }
    tail.Write(24, e.layers);
    tail.Write((byte)e.flag);
    // The checksum the original checks: a hash over the header and two hashes.
    {
        FMemStream sum;
        sum.Write(e.unknown); sum.Write(e.version); sum.Write((byte)e.flag);
        for (int i = 0; i < 5; ++i) sum.WriteString(e.lock[i]);
        typedef const CvWString& (__thiscall *PasswordFn)(void*, int);
        PasswordFn password = (PasswordFn)cv4::proc(hmod, "?getCivPassword@CvInitCore@@QBEABVCvWString@@W4PlayerTypes@@@Z");
        void* ic = (g->*cast_mfp<mfp_p_void_t>(pGetIC))();
        for (int i = 0; i < save_shape().players; ++i) {
            if (password) sum.WriteString((const std::wstring&)password(ic, i));
            else sum.Write(0u);
        }
        sum.WriteString(zmd5);
        Md5 c; c.add(core.data.data(), core.data.size());
        sum.WriteString(c.text());
        static const byte magic[4] = { 0x4D, 0xE6, 0x40, 0xBB };
        sum.Write(4, magic);
        Md5 m; m.add(sum.data.data(), sum.data.size());
        tail.WriteString(m.text());
    }
    ok = ok && fwrite(tail.data.data(), 1, tail.data.size(), f) == tail.data.size();
    ok = fflush(f) == 0 && ok;
    ok = fclose(f) == 0 && ok;
    if (ok) ok = MoveFileExA(tmp.c_str(), path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    if (!ok) DeleteFileA(tmp.c_str());
    fprintf(stderr, "Cv4SaveLoad: %s %s: %lu bytes of game data, %u signs, %lu ms\n",
            ok ? "saved" : "FAILED to save", path, raw, (unsigned)signs.size(), GetTickCount() - t0);
    return ok ? 1 : 0;
}

int cv4_load_savefile(HMODULE hMod, void* p_globals, const char* path) {
    if (!hMod || !p_globals || !path) return 0;
    if (!zlib_resolve()) return 0;

    FILE* f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "Cv4SaveLoad: fopen %s failed\n", path);
        return 0;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    fprintf(stderr, "Cv4SaveLoad: opened %s (%ld bytes)\n", path, size);

    FFileStream file(f, 0, size);

    // ── Header: SAVE_VERSION, mod path/md5, marker, version, 4 md5 hashes,
    //    InitCore payload size. We read all of these but only log the
    //    summary; individual fields aren't useful unless something fails.
    unsigned int save_version = 0;
    file.Read(&save_version);
    Envelope env;
    env.version = save_version;
    file.ReadString(env.mod);
    file.ReadString(env.modMd5);
    file.Read(&env.unknown);
    for (int i = 0; i < 5; ++i) file.ReadString(env.lock[i]);   // set when assets are locked
    unsigned int init_core_size = 0;
    file.Read(&init_core_size);
    long init_core_start_pos = ftell(f);
    fprintf(stderr, "Cv4SaveLoad: SAVE_VERSION=%u init_core_size=%u\n",
            save_version, init_core_size);

    HMODULE hmod = hMod;

    // ── CvInitCore::read into the LOADED init core
    FARPROC pGetLoadedIC = cv4::proc(hmod, "?getLoadedInitCore@CvGlobals@@QAEAAVCvInitCore@@XZ");
    FARPROC pGetIC       = cv4::proc(hmod, "?getInitCore@CvGlobals@@QAEAAVCvInitCore@@XZ");
    FARPROC pICRead      = cv4::proc(hmod, "?read@CvInitCore@@UAEXPAVFDataStreamBase@@@Z");
    FARPROC pICResetGame = cv4::proc(hmod, "?resetGame@CvInitCore@@QAEXPAV1@_N1@Z");
    FARPROC pICResetPlrs = cv4::proc(hmod, "?resetPlayers@CvInitCore@@QAEXPAV1@_N1@Z");
    FARPROC pICSetActive = cv4::proc(hmod, "?setActivePlayer@CvInitCore@@QAEXW4PlayerTypes@@@Z");
    FARPROC pICSetType   = cv4::proc(hmod, "?setType@CvInitCore@@QAEXW4GameType@@@Z");
    if (!pGetLoadedIC || !pGetIC || !pICRead || !pICResetGame || !pICResetPlrs || !pICSetActive || !pICSetType) {
        fprintf(stderr, "Cv4SaveLoad: missing required InitCore exports\n");
        fclose(f);
        return 0;
    }

    StubObj* p_globals_obj = (StubObj*)p_globals;
    void* p_loaded_ic = (p_globals_obj->*cast_mfp<mfp_p_void_t>(pGetLoadedIC))();
    void* p_main_ic   = (p_globals_obj->*cast_mfp<mfp_p_void_t>(pGetIC))();

    /* The original readies this object before reading into it; Caveman2Cosmos
     * makes its list of game options only then. -1 = no game mode yet. */
    if (FARPROC pICInit = cv4::proc(hmod, "?init@CvInitCore@@QAEXW4GameMode@@@Z")) {
        typedef void (__thiscall *InitFn)(void*, int);
        ((InitFn)pICInit)(p_loaded_ic, -1);
    }

    FDataStreamBase* p_stream_for_ic = &file;
    if (!seh_call_member_1p(p_loaded_ic, (void*)pICRead, p_stream_for_ic,
                            "CvInitCore::read") || file.failed()) {
        fprintf(stderr, "Cv4SaveLoad: ABORT — header/CvInitCore unreadable\n");
        fclose(f);
        return 0;
    }

    long init_core_end_pos = ftell(f);
    if ((unsigned int)(init_core_end_pos - init_core_start_pos) != init_core_size) {
        fprintf(stderr, "Cv4SaveLoad: WARN — InitCore read %ld bytes, header said %u\n",
                init_core_end_pos - init_core_start_pos, init_core_size);
    }

    // AoE workaround — pre-copy slot arrays from loaded→main BEFORE
    // resetPlayers fires. Issue: AoE's CvInitCore::setColor has a hardcoded
    // "color conflict check" that triggers only when slot==50 AND color!=-1.
    // The check iterates players 50, 51, 52, ... reading
    // CvGlobals.getInitCore().getCiv(playerID) for each. resetPlayer
    // processes slots in ascending order, so when slot 50 runs the main IC
    // still has -1 for slots 51/52 (they haven't been copied yet). AoE's
    // getCivilizationInfo doesn't bounds-check, so getCivilizationInfo(-1)
    // returns a wild pointer and getDefaultPlayerColor AVs at this+0x140.
    //
    // Pre-copying every slot array means resetPlayer's setColor finds valid
    // civs for ALL slots no matter the iteration order. Verified via windbg
    // [project_save_load_in_progress]: slot-51 check reads mainIC.m_aeCiv[51]
    // and crashes when that's -1. Save format author: 0e3c2f28 (main IC's
    // m_aeCiv array — 53 dwords).
    //
    // MAX_PLAYERS for the AoE DLL is 53 (resetPlayers loop has hardcoded
    // `cmp edi, 35h`). The slot arrays are heap-allocated to that exact
    // size at CvInitCore construction; a 53-dword copy fits safely.
    //
    // Only the civs matter for that check, and they go through the exported
    // accessors: member offsets move whenever the mod DLL is rebuilt, and a
    // memcpy through a stale one corrupts the heap silently.
    {
        const int kAoEMaxPlayers = save_shape().players;
        typedef int  (__thiscall *GetCivFn)(void*, int);
        typedef void (__thiscall *SetCivFn)(void*, int, int);
        GetCivFn getCiv = (GetCivFn)cv4::proc(
            hmod, "?getCiv@CvInitCore@@QBE?AW4CivilizationTypes@@W4PlayerTypes@@@Z");
        SetCivFn setCiv = (SetCivFn)cv4::proc(
            hmod, "?setCiv@CvInitCore@@QAEXW4PlayerTypes@@W4CivilizationTypes@@@Z");
        if (!getCiv || !setCiv) {
            fprintf(stderr, "Cv4SaveLoad: ABORT — CvInitCore::getCiv/setCiv not exported\n");
            fclose(f);
            return 0;
        }
        for (int i = 0; i < kAoEMaxPlayers; ++i)
            setCiv(p_main_ic, i, getCiv(p_loaded_ic, i));
        fprintf(stderr, "Cv4SaveLoad: pre-copied %d civs (barbarians: %d)\n",
                kAoEMaxPlayers, getCiv(p_main_ic, save_shape().civs));
    }

    // Diagnostic: dump every getNumXxxInfos value the DLL has loaded. Stream
    // drift inside CvGame::read manifests when one of these counts is smaller
    // than what the save was authored against (CvGame::read iterates that
    // many ints; under-iterating leaves the stream lagging, and a downstream
    // Read(&uint) picks up garbage → ridiculous push_back count → AV).
    {
        struct { const char* name; const char* mangled; } counts[] = {
            { "CivilizationInfos",     "?getNumCivilizationInfos@CvGlobals@@QAEHXZ"       },
            { "LeaderHeadInfos",       "?getNumLeaderHeadInfos@CvGlobals@@QAEHXZ"         },
            { "EraInfos",              "?getNumEraInfos@CvGlobals@@QAEHXZ"                },
            { "WorldInfos",            "?getNumWorldInfos@CvGlobals@@QAEHXZ"              },
            { "ClimateInfos",          "?getNumClimateInfos@CvGlobals@@QAEHXZ"            },
            { "SeaLevelInfos",         "?getNumSeaLevelInfos@CvGlobals@@QAEHXZ"           },
            { "GameSpeedInfos",        "?getNumGameSpeedInfos@CvGlobals@@QAEHXZ"          },
            { "CalendarInfos",         "?getNumCalendarInfos@CvGlobals@@QAEHXZ"           },
            { "HandicapInfos",         "?getNumHandicapInfos@CvGlobals@@QAEHXZ"           },
            { "TerrainInfos",          "?getNumTerrainInfos@CvGlobals@@QAEHXZ"            },
            { "FeatureInfos",          "?getNumFeatureInfos@CvGlobals@@QAEHXZ"            },
            { "BonusInfos",            "?getNumBonusInfos@CvGlobals@@QAEHXZ"              },
            { "ImprovementInfos",      "?getNumImprovementInfos@CvGlobals@@QAEHXZ"        },
            { "RouteInfos",            "?getNumRouteInfos@CvGlobals@@QAEHXZ"              },
            { "UnitInfos",             "?getNumUnitInfos@CvGlobals@@QAEHXZ"               },
            { "UnitClassInfos",        "?getNumUnitClassInfos@CvGlobals@@QAEHXZ"          },
            { "BuildingInfos",         "?getNumBuildingInfos@CvGlobals@@QAEHXZ"           },
            { "BuildingClassInfos",    "?getNumBuildingClassInfos@CvGlobals@@QAEHXZ"      },
            { "ProjectInfos",          "?getNumProjectInfos@CvGlobals@@QAEHXZ"            },
            { "CivicInfos",            "?getNumCivicInfos@CvGlobals@@QAEHXZ"              },
            { "VoteInfos",             "?getNumVoteInfos@CvGlobals@@QAEHXZ"               },
            { "ReligionInfos",         "?getNumReligionInfos@CvGlobals@@QAEHXZ"           },
            { "CorporationInfos",      "?getNumCorporationInfos@CvGlobals@@QAEHXZ"        },
            { "VoteSourceInfos",       "?getNumVoteSourceInfos@CvGlobals@@QAEHXZ"         },
            { "SpecialUnitInfos",      "?getNumSpecialUnitInfos@CvGlobals@@QAEHXZ"        },
            { "SpecialBuildingInfos",  "?getNumSpecialBuildingInfos@CvGlobals@@QAEHXZ"    },
            { "VictoryInfos",          "?getNumVictoryInfos@CvGlobals@@QAEHXZ"            },
            { "PromotionInfos",        "?getNumPromotionInfos@CvGlobals@@QAEHXZ"          },
            { "TechInfos",             "?getNumTechInfos@CvGlobals@@QAEHXZ"               },
            { "EventTriggerInfos",     "?getNumEventTriggerInfos@CvGlobals@@QAEHXZ"       },
            { "EventInfos",            "?getNumEventInfos@CvGlobals@@QAEHXZ"              },
        };
        StubObj* g = (StubObj*)p_globals;
        typedef int (StubObj::*getter_t)();
        fprintf(stderr, "Cv4SaveLoad: DLL info counts (before CvGame::read):\n");
        for (size_t i = 0; i < sizeof(counts)/sizeof(counts[0]); ++i) {
            FARPROC fn = cv4::proc(hmod, counts[i].mangled);
            if (!fn) { fprintf(stderr, "  %-22s = (export missing)\n", counts[i].name); continue; }
            union { void* raw; getter_t m; } u; u.raw = (void*)fn;
            int n = (g->*(u.m))();
            fprintf(stderr, "  %-22s = %d\n", counts[i].name, n);
        }
    }

    // Diagnostic: read m_eWorldSize from both InitCores. Layout (verified):
    // resetGame/resetPlayers propagate the loaded init core's slot config
    // (worldSize, civs, leaders, slot status) into the main init core.
    StubObj* p_main_ic_obj = (StubObj*)p_main_ic;
    (p_main_ic_obj->*cast_mfp<mfp_v_pCore_b_b_t>(pICResetGame))(p_loaded_ic, true, false);
    (p_main_ic_obj->*cast_mfp<mfp_v_pCore_b_b_t>(pICResetPlrs))(p_loaded_ic, true, false);

    // Force active player slot 0 + GameType = GAME_SP_LOAD. GameType order
    // (CvEnums.h): NONE=-1, SP_NEW=0, SP_SCENARIO=1, SP_LOAD=2, MP_NEW=3,
    // MP_SCENARIO=4, MP_LOAD=5. Passing 5 makes getMultiplayer() true.
    // Hot seat: HOTSEAT_NEW=6, HOTSEAT_SCENARIO=7, HOTSEAT_LOAD=8.
    typedef int (__thiscall *TypeFn)(void*);
    typedef int (__thiscall *StatusFn)(void*, int);
    TypeFn   icType   = (TypeFn)cv4::proc(hmod, "?getType@CvInitCore@@QBE?AW4GameType@@XZ");
    StatusFn icStatus = (StatusFn)cv4::proc(hmod, "?getSlotStatus@CvInitCore@@QBE?AW4SlotStatus@@W4PlayerTypes@@@Z");
    std::vector<int> humans;                      // SS_TAKEN = 3
    for (int i = 0; icStatus && i < save_shape().civs; ++i) if (icStatus(p_loaded_ic, i) == 3) humans.push_back(i);
    if (humans.empty()) humans.push_back(0);
    const int savedType = icType ? icType(p_loaded_ic) : 2;
    int active = humans[0];
    (p_main_ic_obj->*cast_mfp<mfp_v_int_t>(pICSetActive))(active);
    (p_main_ic_obj->*cast_mfp<mfp_v_int_t>(pICSetType))(savedType >= 6 && savedType <= 8 ? 8 : 2);

    // ── Post-IC marker
    unsigned int marker_b = 1;
    file.Read(&marker_b);

    // ── Decompression stream over remaining file
    FDecompressStream decomp(&file);

    // CvGame::read, CvMap::read, CvTeam::read × MAX_TEAMS (=18), CvPlayer::read × MAX_PLAYERS (=18),
    // CvEventReporter::readStatistics
    FARPROC pGetGame   = cv4::proc(hmod, "?getGame@CvGlobals@@QAEAAVCvGameAI@@XZ");
    FARPROC pGetMap    = cv4::proc(hmod, "?getMap@CvGlobals@@QAEAAVCvMap@@XZ");
    FARPROC pGameRead  = cv4::proc(hmod, "?read@CvGame@@UAEXPAVFDataStreamBase@@@Z");
    FARPROC pMapRead   = cv4::proc(hmod, "?read@CvMap@@UAEXPAVFDataStreamBase@@@Z");
    FARPROC pGetTeam   = cv4::proc(hmod, "?getTeamNonInl@CvTeamAI@@SAAAV1@W4TeamTypes@@@Z");
    FARPROC pGetPlayer = cv4::proc(hmod, "?getPlayerNonInl@CvPlayerAI@@SAAAV1@W4PlayerTypes@@@Z");
    // CvTeam::read and CvPlayer::read are virtual but NOT in the export
    // table. Dispatch via vtable slot (counted from SDK header):
    //   CvTeam: vtable[33] = read    (33 virtuals declared before)
    //   CvPlayer: vtable[64] = read  (64 virtuals declared before)
    const int CV_TEAM_READ_SLOT   = 33;
    const int CV_PLAYER_READ_SLOT = save_shape().playerRead;
    FARPROC pERInst    = cv4::proc(hmod, "?getInstance@CvEventReporter@@SAAAV1@XZ");
    FARPROC pERReadSt  = cv4::proc(hmod, "?readStatistics@CvEventReporter@@QAEXPAVFDataStreamBase@@@Z");

    if (!pGetGame || !pGameRead || !pMapRead || !pGetTeam || !pGetPlayer) {
        fprintf(stderr, "Cv4SaveLoad: missing read exports\n");
        fclose(f);
        return 0;
    }

    void* p_game = (p_globals_obj->*cast_mfp<mfp_p_void_t>(pGetGame))();
    void* p_map  = (p_globals_obj->*cast_mfp<mfp_p_void_t>(pGetMap))();
    unsigned long c0 = decomp.bytes_consumed();
    FDataStreamReadOnly::trace_reads() = true;
    // Dispatch virtually: the object is a CvGameAI, whose read() calls
    // CvGame::read and then reads its own record. Calling the exported
    // CvGame::read directly leaves that record in the stream. (It was once
    // skipped as a fixed 12-byte "bridge"; newer DLLs write it as a tagged
    // record of varying length, so skipping misaligned CvMap::read and
    // corrupted the heap.) CvGame's vtable: [0] dtor, [1] read, [2] write.
    const int CV_GAME_READ_SLOT = 1;
    void* fn_game_read = (*(void***)p_game)[CV_GAME_READ_SLOT];
    if (!seh_call_member_1p(p_game, fn_game_read, (FDataStreamBase*)&decomp,
                            "CvGame::read") || decomp.failed()) {
        FDataStreamReadOnly::trace_reads() = false;
        fprintf(stderr, "Cv4SaveLoad: ABORT — CvGame::read failed at consumed=%lu\n",
                decomp.bytes_consumed());
        fclose(f); return 0;
    }
    FDataStreamReadOnly::trace_reads() = false;
    fprintf(stderr, "Cv4SaveLoad: CvGame::read consumed %lu bytes\n",
            decomp.bytes_consumed() - c0);

    c0 = decomp.bytes_consumed();
    if (!seh_call_member_1p(p_map, (void*)pMapRead, (FDataStreamBase*)&decomp,
                            "CvMap::read") || decomp.failed()) {
        fprintf(stderr, "Cv4SaveLoad: ABORT — CvMap::read failed at consumed=%lu\n",
                decomp.bytes_consumed());
        fclose(f); return 0;
    }
    {
        int gw = *(int*)((char*)p_map + 0x04);
        int gh = *(int*)((char*)p_map + 0x08);
        fprintf(stderr, "Cv4SaveLoad: CvMap::read consumed %lu bytes — grid %d×%d\n",
                decomp.bytes_consumed() - c0, gw, gh);
    }

    typedef void* (__cdecl *static_get_t)(int);
    static_get_t fnGetTeam   = (static_get_t)pGetTeam;
    static_get_t fnGetPlayer = (static_get_t)pGetPlayer;

    // AoE defines (CvDefines.h:75-96): MAX_CIV_PLAYERS=50, MAX_PLAYERS=53,
    // MAX_TEAMS=53. But ENGINE writes fewer slots than the DLL's MAX —
    // BARBARIAN_TEAM == ORC_TEAM == MAX_CIV_TEAMS (=50) share the same slot,
    // so the engine writes only 51 team slots (0..50). Similarly 51
    // player slots (0..50) — though we read 53 players to handle the
    // ANIMAL/DEMON slots if present.
    //
    // Verified empirically: modhost reading 53 teams "succeeded" 52 then
    // crashed; bc=3,018,099 (after 51 actual teams) has uiFlag=1 + valid
    // map coords (X=42, Y=22) — that's CvPlayer 0 (the active human).
    // Save's team section is exactly 50*13,516 + 40,548 = 716,348 bytes.
    const int kMaxTeams   = save_shape().civs + 1;
    const int kMaxPlayers = save_shape().civs + 1;
    int teams_loaded = 0;
    for (int i = 0; i < kMaxTeams; ++i) {
        void* p_t = fnGetTeam(i);
        if (!p_t) { fprintf(stderr, "Cv4SaveLoad: team[%d]=NULL\n", i); continue; }
        void** vtbl = *(void***)p_t;
        void* fn_read = vtbl[CV_TEAM_READ_SLOT];
        unsigned long c0_team = decomp.bytes_consumed();
        if (i < 4 || i >= 49) {
            fprintf(stderr, "Cv4SaveLoad: team[%d]::read starting at consumed=%lu\n",
                    i, c0_team);
        }
        if (seh_call_member_1p(p_t, fn_read, (FDataStreamBase*)&decomp,
                               "CvTeam::read") && !decomp.failed()) {
            teams_loaded++;
            if (i < 4 || i >= 49) {
                fprintf(stderr, "Cv4SaveLoad: team[%d]::read OK delta=%lu\n",
                        i, decomp.bytes_consumed() - c0_team);
            }
        } else {
            // The stream is misaligned from here on: reading players from it
            // would fill them with garbage, so the whole load has failed.
            fprintf(stderr, "Cv4SaveLoad: ABORT — team[%d]::read failed at consumed=%lu\n",
                    i, decomp.bytes_consumed());
            fclose(f); return 0;
        }
    }
    fprintf(stderr, "Cv4SaveLoad: %d/%d CvTeam::read OK\n", teams_loaded, kMaxTeams);

    fprintf(stderr, "Cv4SaveLoad: after CvTeam loop consumed=%lu\n",
            decomp.bytes_consumed());
    int players_loaded = 0;
    for (int i = 0; i < kMaxPlayers; ++i) {
        void* p_p = fnGetPlayer(i);
        if (!p_p) { fprintf(stderr, "Cv4SaveLoad: player[%d]=NULL\n", i); continue; }
        void** vtbl = *(void***)p_p;
        void* fn_read = vtbl[CV_PLAYER_READ_SLOT];
        c0 = decomp.bytes_consumed();
        fprintf(stderr, "Cv4SaveLoad: player[%d]::read starting at consumed=%lu\n",
                i, c0);
        /* Trace every read inside player 11 only — that's the one crashing.
         * Filter range covers ~45524 bytes from c0 (the empty-player size). */
        if (i == 11 && kMaxPlayers == 51) {
            FDataStreamReadOnly::trace_bc_lo() = (unsigned long)c0;
            FDataStreamReadOnly::trace_bc_hi() = (unsigned long)c0 + 50000;
            FDataStreamReadOnly::trace_reads() = true;
        }
        if (seh_call_member_1p(p_p, fn_read, (FDataStreamBase*)&decomp,
                               "CvPlayer::read") && !decomp.failed()) {
            players_loaded++;
            fprintf(stderr, "Cv4SaveLoad: player[%d]::read OK delta=%lu\n",
                    i, decomp.bytes_consumed() - c0);
        } else {
            FDataStreamReadOnly::trace_reads() = false;
            fprintf(stderr, "Cv4SaveLoad: ABORT — player[%d]::read failed at delta=%lu consumed=%lu\n",
                    i, decomp.bytes_consumed() - c0, decomp.bytes_consumed());
            fclose(f); return 0;
        }
    }
    fprintf(stderr, "Cv4SaveLoad: %d/%d CvPlayer::read OK\n", players_loaded, kMaxPlayers);

    if (pERInst && pERReadSt) {
        typedef void* (__cdecl *static_get0_t)();
        void* p_er = ((static_get0_t)pERInst)();
        if (seh_call_member_1p(p_er, (void*)pERReadSt, (FDataStreamBase*)&decomp,
                               "CvEventReporter::readStatistics")) {
            fprintf(stderr, "Cv4SaveLoad: CvEventReporter::readStatistics done\n");
        }
    }

    // What follows the compressed part: the scripts' string and the map signs.
    if (decomp.drain()) {
        std::vector<MapSign> signs;
        unsigned int n = 0;
        file.ReadString(env.script);
        file.Read(&env.tailUnknown);
        file.Read(&n);
        for (unsigned int i = 0; i < n && !file.failed(); ++i) {
            MapSign m;
            file.Read(&m.kind); file.Read(&m.x); file.Read(&m.y); file.Read(&m.player);
            file.ReadString(m.text);
            signs.push_back(m);
        }
        file.Read(24, env.layers);
        file.Read(&env.flag);
        if (!file.failed()) { envelope() = env; map_signs() = signs; }
    }
    if (envelope().mod.empty())
        fprintf(stderr, "Cv4SaveLoad: WARN — the end of the save is unreadable; its map signs are lost\n");
    else fprintf(stderr, "Cv4SaveLoad: %u map sign(s)\n", (unsigned)map_signs().size());

    // (Earlier sessions had a verbose post-load player state dump and
    // isAlive() cross-check here. Kept the per-slot status logging in
    // the InitCore loop below, which is enough to verify load worked.)

    // ── CvPlayer::setupGraphical for each alive player ───────────────────
    // Retail BTS engine calls this after savefile load to set up rendering
    // resources. Skipping it leaves CvPlayer in a half-initialized state
    // that crashes CvGame::update.
    FARPROC pPlayerSetupGfx = cv4::proc(hmod, "?setupGraphical@CvPlayer@@QAEXXZ");
    if (pPlayerSetupGfx) {
        int gfx_done = 0;
        for (int i = 0; i < kMaxPlayers; ++i) {
            void* p_p = fnGetPlayer(i);
            if (!p_p) continue;
            char tag[32];
            _snprintf(tag, sizeof(tag), "Player[%d]::setupGraphical", i);
            if (seh_call_member_0p(p_p, (void*)pPlayerSetupGfx, tag)) {
                gfx_done++;
            } else {
                fprintf(stderr, "Cv4SaveLoad: player[%d]::setupGraphical SEH'd\n", i);
            }
        }
        fprintf(stderr, "Cv4SaveLoad: %d/%d CvPlayer::setupGraphical OK\n",
                gfx_done, kMaxPlayers);
    } else {
        fprintf(stderr, "Cv4SaveLoad: ?setupGraphical@CvPlayer@@QAEXXZ not exported\n");
    }

    // ── CvGame::setActivePlayer (post-load) ──────────────────────────────
    // Calling CvGame::setActivePlayer with the human's slot triggers active
    // player switch logic that retail uses to finalize post-load state.
    // Distinct from CvInitCore::setActivePlayer (which we already called).
    // Hot seat: whoever's turn it is goes on.
    if (humans.size() > 1) if (FARPROC pTurn = cv4::proc(hmod, "?isTurnActive@CvPlayer@@QBE_NXZ")) {
        typedef bool (__thiscall *TurnFn)(void*);
        for (size_t k = 0; k < humans.size(); ++k) if (((TurnFn)pTurn)(fnGetPlayer(humans[k]))) { active = humans[k]; break; }
        (p_main_ic_obj->*cast_mfp<mfp_v_int_t>(pICSetActive))(active);
    }
    FARPROC pGameSetActive = cv4::proc(hmod, "?setActivePlayer@CvGame@@QAEXW4PlayerTypes@@_N@Z");
    if (pGameSetActive) {
        if (seh_call_set_active_player(p_game, (void*)pGameSetActive, active)) {
            fprintf(stderr, "Cv4SaveLoad: CvGame::setActivePlayer(%d) called OK\n", active);
        } else {
            fprintf(stderr, "Cv4SaveLoad: CvGame::setActivePlayer(%d) SEH'd\n", active);
        }
    }

    // ── Living-player check ──────────────────────────────────────────────
    // CvPlayer::read restores m_bAlive from the save, so nothing is written
    // here. (This used to poke +0x180 for every configured slot. That is the
    // retail BTS offset, not AoE's, and forcing it would also resurrect civs
    // eliminated before the save: their slot status stays SS_COMPUTER.)
    // A load with nobody alive is not a playable game, so report it.
    FARPROC pIsAlive = cv4::proc(hmod, "?isAlive@CvPlayer@@QBE_NXZ");
    if (pIsAlive) {
        typedef bool (StubObj::*mfp_isAlive_t)();
        int alive = 0;
        for (int i = 0; i < kMaxPlayers - 1; ++i) {   // slot 50 = barbarians
            void* p_p = fnGetPlayer(i);
            if (p_p && (((StubObj*)p_p)->*cast_mfp<mfp_isAlive_t>(pIsAlive))()) ++alive;
        }
        fprintf(stderr, "Cv4SaveLoad: %d living player(s) after load\n", alive);
        if (alive == 0) {
            fprintf(stderr, "Cv4SaveLoad: ABORT — save has no living players\n");
            fclose(f); return 0;
        }
    }

    fclose(f);
    fprintf(stderr, "Cv4SaveLoad: load complete\n");
    return 1;
}

std::string md5_text(const std::string& s) { Md5 m; m.add(s.data(), s.size()); return m.text(); }

static FARPROC replay_fn(const char* name)
{
    HMODULE m = GetModuleHandleA("CvGameCoreDLL.dll");
    return m ? cv4::proc(m, name) : 0;
}

bool replay_write(void* info, const char* path)
{
    typedef void (__thiscall *Write)(void*, FDataStreamBase&);
    Write write = (Write)replay_fn("?write@CvReplayInfo@@QAEXAAVFDataStreamBase@@@Z");
    if (!write) return false;
    FMemStream s;
    write(info, s);
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    const bool ok = fwrite(s.data.data(), 1, s.data.size(), f) == s.data.size();
    if (fclose(f) == 0 && ok) return true;
    remove(path);
    return false;
}

bool replay_read(void* info, const char* path)
{
    typedef bool (__thiscall *Read)(void*, FDataStreamBase&);
    Read read = (Read)replay_fn("?read@CvReplayInfo@@QAE_NAAVFDataStreamBase@@@Z");
    FILE* f = read ? fopen(path, "rb") : 0;
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    FFileStream s(f, 0, ftell(f));
    const bool ok = read(info, s) && !s.failed();
    fclose(f);
    return ok;
}

}  // namespace cv4
