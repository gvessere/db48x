// ****************************************************************************
//  native-sim.h                                                  DB48X project
// ****************************************************************************
//
//   File Description:
//
//     Run native (ARM Thumb-2) code in the simulator with Unicorn, for
//     testing. Included by code.cc (it uses the static api_* functions).
//
//     RPL memory is mapped into the emulated address space in place, so
//     the code sees and changes the real objects; the native API calls go
//     to the real api_* functions; DMCP is emulated: the screen is a
//     buffer of the emulator, keys come from a script.
//
//     Environment:
//       ED_KEYS    file with the script: key codes (1..43), and
//                  shot:NAME   write the screen to $ED_SHOTS/NAME.pbm
//                  wait:MS     no key for MS milliseconds (idle)
//                  stop        end the native call (error) here
//                  rkey:N      key N into DB48x's own queue (typed while
//                              RPL runs: native code reads it too)
//                  select:F    answer to the next SelectFile (F empty:
//                              cancelled)
//                  eval:N      key N into DB48x's queue as the next
//                              Evaluate starts (typed while it runs)
//                  post:N      key N into DB48x's queue when the outermost
//                              native call returns
//                  Keys of a quick burst (no wait of 100 ms or more) that
//                  the code did not read also go to DB48x's queue then.
//       ED_SHOTS   directory for the screen shots (default /tmp)
//       ED_TRACE   print each API call and DMCP call
//
//     The calculator model is the DM42n (Cortex-M33 CPUID, DMCP 0x08000301)
//
// ****************************************************************************

#include <unicorn/unicorn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

int key_used();                                 // sim/dmcp.cpp

namespace native_sim
{

static const uint32_t G_FLASH  = 0x08000000;   // DMCP stubs, flash bytes
static const uint32_t FLASHSZ  = 0x100000;
static const uint32_t G_SDB    = 0x20000000;   // DMCP system data
static const uint32_t G_STACK  = 0x30000000;   // Native stack
static const uint32_t STACKSZ  = 0x10000;
static const uint32_t G_API    = 0x30100000;   // API table and stubs
static const uint32_t G_LCD    = 0x30200000;   // Screen buffer
static const uint32_t G_RPL    = 0x60000000;   // RPL memory
static const uint32_t G_RET    = 0x30110000;   // Return address
static const uint32_t DMCP     = 0x08000300;   // Function table base

static byte    *flash, *stackm, *apim, *lcdm, *sdbm, *scbm;
static uintptr_t rpl_host;                      // Host page of RPL memory
static size_t   rpl_size;
static std::vector<std::string> script;
static size_t   script_pos;
static std::vector<int> keyq;
static std::vector<int> postq;                 // Keys for after the run
static std::vector<int> evalq;                 // Keys for the next Evaluate
static std::vector<std::string> selectq;        // Answers for SelectFile
static int injected;                            // Ours in DB48x's queue

static void inject(int k)
// ----------------------------------------------------------------------------
//   A key typed while RPL runs: into DB48x's own queue
// ----------------------------------------------------------------------------
{
    if (::key_push(k))
        injected++;
}

static bool injected_waiting()
// ----------------------------------------------------------------------------
//   Is one of our keys still in DB48x's queue? (RPL may have taken some;
//   the simulator's own keys there are not ours to take)
// ----------------------------------------------------------------------------
{
    int used = ::key_used();
    if (injected > used)
        injected = used;
    return injected > 0;
}
static uint64_t clock_ms = 100000;
static uint64_t idle_until;
static int      shot_count;
static bool     trace;
static bool     stopped;
static int      depth;                         // Nested native calls


static void init_once()
// ----------------------------------------------------------------------------
//   Buffers and the key script
// ----------------------------------------------------------------------------
{
    if (flash)
        return;
    flash  = (byte *) aligned_alloc(4096, FLASHSZ);
    stackm = (byte *) aligned_alloc(4096, STACKSZ * 8);
    apim   = (byte *) aligned_alloc(4096, 0x20000);
    lcdm   = (byte *) aligned_alloc(4096, 0x4000);
    sdbm   = (byte *) aligned_alloc(4096, 0x1000);
    scbm   = (byte *) aligned_alloc(4096, 0x1000);
    for (uint32_t i = 0; i < FLASHSZ; i++)
        flash[i] = byte(i * 37 + 11 + (i >> 8));
    memset(lcdm, 0xFF, 0x4000);
    memset(sdbm, 0, 0x1000);
    memset(scbm, 0, 0x1000);
    uint32_t cpuid = 0x411FD210;                // Cortex-M33: DM42n / DM32
    memcpy(scbm + 0xD00, &cpuid, 4);
    trace = getenv("ED_TRACE") != nullptr;
    if (const char *f = getenv("ED_KEYS"))
    {
        if (FILE *in = fopen(f, "r"))
        {
            char buf[256];
            while (fscanf(in, "%255s", buf) == 1)
                script.push_back(buf);
            fclose(in);
        }
    }
}


static byte *g2h(uint32_t g, size_t len = 1)
// ----------------------------------------------------------------------------
//   Guest address to host address
// ----------------------------------------------------------------------------
{
    struct { uint32_t g; byte *h; size_t n; } maps[] =
    {
        { G_RPL, (byte *) rpl_host, rpl_size },
        { G_FLASH, flash, FLASHSZ },
        { G_STACK, stackm, STACKSZ * 8 },
        { G_API, apim, 0x20000 },
        { G_LCD, lcdm, 0x4000 },
    };
    for (auto &m : maps)
        if (g >= m.g && g + len <= m.g + m.n)
            return m.h + (g - m.g);
    fprintf(stderr, "native-sim: bad guest address %08x (%zu bytes)\n",
            g, len);
    return nullptr;
}


static uint32_t h2g(const void *h)
// ----------------------------------------------------------------------------
//   Host address in RPL memory to guest address
// ----------------------------------------------------------------------------
{
    return G_RPL + uint32_t(uintptr_t(h) - rpl_host);
}


static void shot(const char *name)
// ----------------------------------------------------------------------------
//   Write the screen as a PBM file
// ----------------------------------------------------------------------------
{
    const char *dir = getenv("ED_SHOTS");
    std::string path = std::string(dir ? dir : "/tmp") + "/" + name + ".pbm";
    FILE *f = fopen(path.c_str(), "wb");
    if (!f)
        return;
    fprintf(f, "P4\n400 240\n");
    for (int y = 0; y < 240; y++)
    {
        byte *line = lcdm + 2 + 52 * y;
        byte row[50];
        for (int xb = 0; xb < 50; xb++)
        {
            byte v = 0;
            for (int b = 0; b < 8; b++)
            {
                int x = xb * 8 + b;
                int bit = 399 - x;
                bool white = (line[bit >> 3] >> (bit & 7)) & 1;
                if (!white)
                    v |= 0x80 >> b;
            }
            row[xb] = v;
        }
        fwrite(row, 1, 50, f);
    }
    fclose(f);
    if (trace)
        fprintf(stderr, "native-sim: shot %s\n", path.c_str());
}


static bool script_step()
// ----------------------------------------------------------------------------
//   Run the script until it gives a key or a wait; false when it ends
// ----------------------------------------------------------------------------
{
    while (script_pos < script.size())
    {
        std::string t = script[script_pos++];
        if (t.rfind("shot:", 0) == 0)
        {
            shot(t.c_str() + 5);
            continue;
        }
        if (t.rfind("wait:", 0) == 0)
        {
            idle_until = clock_ms + atoi(t.c_str() + 5);
            return true;
        }
        if (t.rfind("rkey:", 0) == 0)
        {
            inject(atoi(t.c_str() + 5));
            continue;
        }
        if (t.rfind("select:", 0) == 0)
        {
            selectq.push_back(t.substr(7));
            continue;
        }
        if (t.rfind("eval:", 0) == 0)
        {
            evalq.push_back(atoi(t.c_str() + 5));
            continue;
        }
        if (t.rfind("post:", 0) == 0)
        {
            postq.push_back(atoi(t.c_str() + 5));
            continue;
        }
        if (t == "stop")
        {
            stopped = true;
            return false;
        }
        keyq.push_back(atoi(t.c_str()));
        keyq.push_back(0);
        return true;
    }
    return false;
}


static bool key_available(uc_engine *uc)
// ----------------------------------------------------------------------------
//   Is a key waiting? (runs the script when needed)
// ----------------------------------------------------------------------------
//   Keys typed while RPL runs go to DB48x's own queue (rkey:N, post:N):
//   on the calculator native code and RPL share one queue, so they are
//   seen here too, after the script's keys
{
    if (!keyq.empty())
        return true;
    if (injected_waiting())
        return true;
    if (clock_ms < idle_until)
        return false;
    if (!script_step())
        return false;           // (stops when the code waits, see sleep)
    return !keyq.empty();
}


static uint32_t reg(uc_engine *uc, int r)
{
    uint32_t v = 0;
    uc_reg_read(uc, r, &v);
    return v;
}


static void setreg(uc_engine *uc, int r, uint32_t v)
{
    uc_reg_write(uc, r, &v);
}


static void dmcp_hook(uc_engine *uc, uint64_t addr, uint32_t size, void *)
// ----------------------------------------------------------------------------
//   The DMCP functions the native programs use
// ----------------------------------------------------------------------------
{
    uint32_t off = uint32_t(addr) - DMCP;
    uint32_t r0 = reg(uc, UC_ARM_REG_R0);
    uint32_t res = 0;
    switch (off)
    {
    case 40:  res = G_LCD + 2 + 52 * r0; break;          // lcd_line_addr
    case 52:                                              // forced refresh
    case 32:  break;
    case 380: res = key_available(uc) ? 0 : 1; break;    // key_empty
    case 392:                                             // key_pop
        if (key_available(uc))
        {
            if (!keyq.empty())
            {
                res = keyq.front();
                keyq.erase(keyq.begin());
            }
            else
            {
                res = ::key_pop();
                injected--;
            }
        }
        break;
    case 516:                                             // sys_delay
        clock_ms += r0;
        if (keyq.empty() && script_pos >= script.size() &&
            clock_ms >= idle_until + 5000)
            goto script_end;
        break;
    case 524: clock_ms += 1; res = uint32_t(clock_ms); break;
    case 536:                                             // sys_sleep
        if (!key_available(uc))
        {
            if (clock_ms < idle_until)
                clock_ms = idle_until;
            else if (script_pos >= script.size())
                goto script_end;
        }
        break;
    case 204: res = 0; break;                             // rtc_read
    default:  break;
    script_end:
        fprintf(stderr, "native-sim: end of the key script\n");
        stopped = true;
        uc_emu_stop(uc);
        break;
    }
    if (trace && off != 524 && off != 380 && off != 516)
        fprintf(stderr, "native-sim: dmcp %u r0=%u -> %u\n", off, r0, res);
    setreg(uc, UC_ARM_REG_R0, res);
}


static uc_engine *map_all(uc_engine *uc)
// ----------------------------------------------------------------------------
//   The memory map
// ----------------------------------------------------------------------------
{
    uc_mem_map_ptr(uc, G_FLASH, FLASHSZ, UC_PROT_ALL, flash);
    uc_mem_map_ptr(uc, G_SDB, 0x1000, UC_PROT_ALL, sdbm);
    uc_mem_map_ptr(uc, G_STACK, STACKSZ * 8, UC_PROT_ALL, stackm);
    uc_mem_map_ptr(uc, G_API, 0x20000, UC_PROT_ALL, apim);
    uc_mem_map_ptr(uc, G_LCD, 0x4000, UC_PROT_ALL, lcdm);
    uc_mem_map_ptr(uc, 0xE000E000, 0x1000, UC_PROT_ALL, scbm);
    uc_mem_map_ptr(uc, G_RPL, rpl_size, UC_PROT_ALL, (void *) rpl_host);
    return uc;
}


static bool aborted;                            // Stopped: the code moved


static void api_hook(uc_engine *uc, uint64_t addr, uint32_t size, void *)
// ----------------------------------------------------------------------------
//   A call to the native API table: run the real function
// ----------------------------------------------------------------------------
{
    uint32_t idx = (uint32_t(addr) - (G_API + 0x100)) / 4;
    uint32_t r0 = reg(uc, UC_ARM_REG_R0);
    uint32_t r1 = reg(uc, UC_ARM_REG_R1);
    uint32_t sp = reg(uc, UC_ARM_REG_SP);
    int res = 0;
    if (sp & 7)
        fprintf(stderr, "native-sim: API %u called with sp %08x not "
                "8-byte aligned\n", idx, sp);
    // On the calculator the API function runs on the same stack: its
    // frames overwrite what is below sp before it reads its arguments
    for (uint32_t a = sp - 2048; a < sp; a++)
        if (byte *h = g2h(a, 1))
            *h = 0xA5;
    switch (idx)
    {
    case 1: res = api_depth(); break;
    case 2: res = api_push_integer(int32_t(r0)); break;
    case 3:
    {
        int32_t v = 0;
        res = api_pop_integer(&v);
        if (byte *h = g2h(r0, 4))
            memcpy(h, &v, 4);
        break;
    }
    case 4: res = api_push_unsigned(r0); break;
    case 9:
    {
        byte *h = g2h(r0, r1 ? r1 : 1);
        if (!h)
        {
            res = 1;
            break;
        }
        // The source may move if pushing collects garbage: copy it
        std::vector<char> tmp((char *) h, (char *) h + r1);
        res = api_push_text(tmp.data(), r1);
        break;
    }
    case 10:
    {
        byte *hl = g2h(r1, 4);
        uint32_t cap = 0;
        memcpy(&cap, hl, 4);
        size_t len = cap;
        byte *hb = cap ? g2h(r0, cap) : flash;
        res = api_pop_text((char *) hb, &len);
        uint32_t l32 = uint32_t(len);
        memcpy(hl, &l32, 4);
        break;
    }
    case 11:
    {
        byte *h = g2h(r0, r1 ? r1 : 1);
        std::string src((char *) h, r1);
        if (trace)
            fprintf(stderr, "native-sim: Evaluate [%s]\n", src.c_str());
        for (int k : evalq)                     // Typed while it runs
            inject(k);
        evalq.clear();
        bool tail = (reg(uc, UC_ARM_REG_LR) | 1) == (G_RET | 1);
        res = evaluate_for_native(src.data(), r1, tail);
        if (trace)
            fprintf(stderr, "native-sim:   -> %d %s depth %u\n", res,
                    rt.error() ? (cstring) rt.error() : "",
                    (unsigned) rt.depth());
        break;
    }
    case 12:
    {
        static char msg[128];
        byte *h = g2h(r0, 1);
        snprintf(msg, sizeof(msg), "%s", h ? (char *) h : "?");
        res = api_error(msg);
        break;
    }
    case 13: res = api_interrupted(); break;
    case 14:                                        // ReadFile
    case 15:                                        // WriteFile
    {
        uint32_t r2 = reg(uc, UC_ARM_REG_R2);
        uint32_t r3 = reg(uc, UC_ARM_REG_R3);
        byte *hn = g2h(r0, 1);
        if (!hn)
        {
            res = 1;
            break;
        }
        std::string name((char *) hn);
        if (idx == 14)
        {
            byte *hl = g2h(r3, 4);
            uint32_t l32 = 0;
            memcpy(&l32, hl, 4);
            size_t len = l32;
            res = api_read_file(name.c_str(), r1, r2, &len);
            l32 = uint32_t(len);
            memcpy(hl, &l32, 4);
        }
        else
        {
            res = api_write_file(name.c_str(), r1, r2, r3);
        }
        break;
    }
    case 19:                                        // ReadFileAt
    {
        uint32_t r2 = reg(uc, UC_ARM_REG_R2);
        uint32_t r3 = reg(uc, UC_ARM_REG_R3);
        byte *hn = g2h(r0, 1);
        byte *ha = g2h(r3, 8);
        if (!hn || !ha)
        {
            res = 1;
            break;
        }
        std::string name((char *) hn);
        uint32_t args[2];
        memcpy(args, ha, 8);
        res = api_read_file_at(name.c_str(), r1, r2, args);
        memcpy(ha, args, 8);
        break;
    }
    case 17:                                        // SelectFile
    case 18:                                        // SelectNewFile
    {
        // The selection screen is a dialog: the script answers it (for
        // SelectNewFile, a name without extension gets ext, as typed)
        uint32_t r3 = reg(uc, UC_ARM_REG_R3);
        byte *hn = g2h(r3, 64);
        res = 1;
        if (hn && !selectq.empty())
        {
            std::string pick = selectq.front();
            selectq.erase(selectq.begin());
            if (idx == 18 && !pick.empty() &&
                pick.find('.') == std::string::npos)
            {
                byte *he = g2h(reg(uc, UC_ARM_REG_R2), 8);
                if (he)
                    pick += std::string((const char *) he);
            }
            snprintf((char *) hn, 64, "%s", pick.c_str());
            res = pick.empty() ? 1 : 0;
        }
        if (trace)
            fprintf(stderr, "native-sim: SelectFile -> %d\n", res);
        break;
    }
    case 16:                                        // Assemble
    {
        uint32_t r2 = reg(uc, UC_ARM_REG_R2);
        uint32_t r3 = reg(uc, UC_ARM_REG_R3);
        char *err = r3 ? (char *) g2h(r3, 64) : nullptr;
        res = api_assemble(r0, r1, r2, err);
        break;
    }
    case 20:                                        // NewData
        res = api_new_data(r0);
        break;
    case 21:                                        // DataBytes
    {
        uint32_t r2 = reg(uc, UC_ARM_REG_R2);
        byte    *hp = g2h(r1, 4);
        byte    *hl = g2h(r2, 4);
        byte    *ptr = nullptr;
        size_t   len = 0;
        res = hp && hl ? api_data_bytes(r0, &ptr, &len) : 1;
        if (!res)
        {
            uint32_t gp = h2g(ptr);
            uint32_t l32 = uint32_t(len);
            memcpy(hp, &gp, 4);
            memcpy(hl, &l32, 4);
        }
        break;
    }
    case 22:                                        // ResizeData
        res = api_resize_data(r0, r1);
        break;
    default:
        fprintf(stderr, "native-sim: API %u not emulated\n", idx);
        res = 1;
    }
    if (trace && idx != 11)
        fprintf(stderr, "native-sim: API %u (%08x, %08x) -> %d\n",
                idx, r0, r1, res);
    // As on the calculator: never return into code that moved
    bool tail = (reg(uc, UC_ARM_REG_LR) | 1) == (G_RET | 1);
    if (!tail && native_runs && native_runs->moved())
    {
        fprintf(stderr, "native-sim: the running code moved from %p to %p "
                "during API %u\n", (void *) native_runs->start,
                (void *) native_runs->entry(), idx);
        rt.error(native_moved_message);
        aborted = true;
        uc_emu_stop(uc);
        res = 1;
    }
    setreg(uc, UC_ARM_REG_R0, uint32_t(res));
}


static int native_sim_call(byte *entry, size_t len)
// ----------------------------------------------------------------------------
//   Run the code where execute() placed it, with Unicorn
// ----------------------------------------------------------------------------
//   Returns the status of the code, or -1 if the emulation failed (the
//   error is then set)
{
    init_once();
    byte *lo = rt.memory_low();
    byte *hi = rt.memory_high();
    rpl_host = uintptr_t(lo) & ~uintptr_t(4095);
    rpl_size = ((uintptr_t(hi) - rpl_host) + 4095) & ~size_t(4095);

    uc_engine *uc = nullptr;
    if (uc_open(UC_ARCH_ARM, uc_mode(UC_MODE_THUMB | UC_MODE_MCLASS), &uc))
    {
        rt.error("Native code emulator unavailable");
        return -1;
    }
    map_all(uc);

    // API table: word 0 version, then stubs (bx lr) at G_API + 0x100
    uint32_t *table = (uint32_t *) g2h(G_API, 64);
    table[0] = NATIVE_API_VERSION;
    for (int i = 1; i < NATIVE_API_COUNT; i++)
    {
        table[i] = (G_API + 0x100 + 4 * i) | 1;
        byte *s = g2h(G_API + 0x100 + 4 * i, 4);
        s[0] = 0x70; s[1] = 0x47; s[2] = 0x00; s[3] = 0xBF;
    }
    // DMCP stubs: bx lr at each entry
    for (uint32_t off = 0; off < 700; off += 2)
    {
        byte *s = g2h(DMCP + off, 2);
        s[0] = 0x70; s[1] = 0x47;
    }
    byte *ret = g2h(G_RET, 4);
    ret[0] = 0x00; ret[1] = 0xBF; ret[2] = 0x00; ret[3] = 0xBF;

    uc_hook h1, h2;
    uc_hook_add(uc, &h1, UC_HOOK_CODE, (void *) api_hook, nullptr,
                G_API + 0x100, G_API + 0x100 + 4 * NATIVE_API_COUNT - 1);
    uc_hook_add(uc, &h2, UC_HOOK_CODE, (void *) dmcp_hook, nullptr,
                DMCP, DMCP + 700);

    uint32_t sp = G_STACK + STACKSZ * 8 - 64 - 0x1000 * depth;
    setreg(uc, UC_ARM_REG_SP, sp);
    setreg(uc, UC_ARM_REG_R0, G_API);
    setreg(uc, UC_ARM_REG_R9, G_API);
    setreg(uc, UC_ARM_REG_LR, G_RET | 1);

    bool saved_aborted = aborted;
    aborted = false;
    depth++;
    stopped = false;
    uint32_t start = h2g(entry) | 1;
    if (trace)
        fprintf(stderr, "native-sim: run %zu bytes at %08x\n", len, start);
    uc_err err = uc_emu_start(uc, start, G_RET, 0, 0);
    if (depth == 1)
    {
        // Keys of a quick burst the code did not read (script keys until a
        // wait of 100 ms or more) reach DB48x's queue as on the calculator,
        // pressed while RPL runs. Then the keys typed after the run.
        while (!keyq.empty())
        {
            if (keyq.front())
                inject(keyq.front());
            keyq.erase(keyq.begin());
        }
        while (script_pos < script.size() && clock_ms >= idle_until)
        {
            const std::string &t = script[script_pos];
            if (t.rfind("wait:", 0) == 0)
            {
                if (atoi(t.c_str() + 5) >= 100)
                    break;
            }
            else if (t.rfind("shot:", 0) == 0 || t.rfind("post:", 0) == 0 ||
                     t.rfind("rkey:", 0) == 0 || t.rfind("eval:", 0) == 0 ||
                     t.rfind("select:", 0) == 0 ||
                     t == "stop")
                break;
            else
                inject(atoi(t.c_str()));
            script_pos++;
        }
        for (int k : postq)
            inject(k);
        if (trace && !postq.empty())
            fprintf(stderr, "native-sim: %zu keys typed after the run\n",
                    postq.size());
        postq.clear();
    }
    depth--;
    bool was_aborted = aborted;
    aborted = saved_aborted;
    uint32_t pc = reg(uc, UC_ARM_REG_PC);
    uint32_t status = reg(uc, UC_ARM_REG_R0);
    if (was_aborted)
    {
        uc_close(uc);
        return 1;
    }
    if (err || (pc != G_RET && !stopped))
    {
        fprintf(stderr, "native-sim: emulation stopped at pc %08x: %s\n",
                pc, uc_strerror(err));
        for (int r = 0; r <= 12; r++)
            fprintf(stderr, " r%d=%08x", r, reg(uc, UC_ARM_REG_R0 + r));
        fprintf(stderr, " sp=%08x lr=%08x\n", reg(uc, UC_ARM_REG_SP),
                reg(uc, UC_ARM_REG_LR));
        uc_close(uc);
        rt.error("Native code crashed (emulator)");
        return -1;
    }
    uc_close(uc);
    if (stopped && pc != G_RET)
    {
        rt.error("Key script ended");
        return -1;
    }
    return int(status);
}

} // namespace native_sim

using native_sim::native_sim_call;
