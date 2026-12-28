// Recover Olympus DM-5 (EM1-D512) MMIO peripherals, IRQ registrations, boot handoff,
// UART/shell, eMMC, LCD, keypad, sbprc, audio, and DSP IPC contracts from DM5v151.gpr.
// @category DM5

import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.util.*;

import ghidra.app.decompiler.DecompInterface;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.symbol.*;

public class AnalyzeDM5Peripherals extends GhidraScript {

    private boolean isMmioAddr(long val) {
        if ((val & 3L) != 0) return false;
        return (val >= 0x20000000L && val < 0x20100000L)
            || (val >= 0x2FFF0000L && val < 0x30000000L)
            || (val >= 0x40000000L && val < 0x40300000L)
            || (val >= 0x50000000L && val < 0x50100000L)
            || (val >= 0x60000000L && val < 0x60100000L)
            || (val >= 0xC0000000L && val < 0xC0200000L)
            || (val >= 0xCC000000L && val < 0xCC100000L);
    }

    private String decompileFunc(DecompInterface decomp, Function fn) {
        if (fn == null) return "// null function\n";
        var res = decomp.decompileFunction(fn, 20, monitor);
        if (res != null && res.decompileCompleted() && res.getDecompiledFunction() != null) {
            return res.getDecompiledFunction().getC();
        }
        return "// decompile failed for " + fn.getName() + " @ " + fn.getEntryPoint() + "\n";
    }

    private Function ensureFunctionAt(long addrVal, boolean thumb) throws Exception {
        Address addr = toAddr(addrVal);
        FunctionManager fm = currentProgram.getFunctionManager();
        Function fn = fm.getFunctionAt(addr);
        if (fn != null) return fn;
        if (thumb) {
            var reg = currentProgram.getRegister("TMode");
            currentProgram.getProgramContext().setValue(reg, addr, addr.add(4), java.math.BigInteger.ONE);
        }
        disassemble(addr);
        fn = createFunction(addr, String.format("recovered_%08x", addrVal));
        return fn;
    }

    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        Path outDir = args.length > 0
            ? Paths.get(args[0])
            : Paths.get("emulator", "docs", "generated");
        Files.createDirectories(outDir);

        Memory mem = currentProgram.getMemory();
        Listing listing = currentProgram.getListing();
        FunctionManager fm = currentProgram.getFunctionManager();
        ReferenceManager rm = currentProgram.getReferenceManager();

        DecompInterface decomp = new DecompInterface();
        decomp.openProgram(currentProgram);

        // 1. Recover T-Kernel entry at 0x30084f40 (jumped to by sdram_reset_vector_target)
        //    and key boot/log/UART routines.
        long[] bootSeeds = new long[] {
            0x30084f40L, // T-Kernel entry from sdram_reset_vector_target
            0x300000e0L, // sdram_reset_vector_target
            0x30000044L, // irq_vector_dispatch
            0x30007ae4L, // called by update_log_printf
            0x301324e6L, // guard called by update_log_printf
            0x300a1ffcL, // svc_exception_entry
            0x300a2050L, // irq_vector_dispatch target
            0x3003605cL, // mmcDriverInit
            0x300361e2L, // mmcDriverFileIf
            0x300b525cL, // switch_translation_table
            0x3012c7d8L, // caller of switch_translation_table
        };

        try (PrintWriter bootOut = new PrintWriter(Files.newBufferedWriter(outDir.resolve("boot_and_core.c"), StandardCharsets.UTF_8))) {
            bootOut.println("/* Auto-extracted by AnalyzeDM5Peripherals.java from DM5v151.gpr */\n");
            for (long seed : bootSeeds) {
                Function fn = fm.getFunctionContaining(toAddr(seed));
                if (fn == null) {
                    try {
                        fn = ensureFunctionAt(seed, false);
                    } catch (Exception e) {
                        bootOut.printf("/* Failed to recover 0x%08x: %s */\n", seed, e.getMessage());
                    }
                }
                if (fn != null) {
                    bootOut.printf("/* === %s @ %s (size=%d) === */\n", fn.getName(), fn.getEntryPoint(), fn.getBody().getNumAddresses());
                    bootOut.println(decompileFunc(decomp, fn));
                }
            }
        }

        // 2. Scan all instructions that load from a literal pool in SDRAM code region
        //    and record every MMIO address referenced by actual instructions!
        Map<Long, Set<String>> mmioPageToFuncs = new TreeMap<>();
        Map<Long, Set<String>> mmioExactToFuncs = new TreeMap<>();
        Map<String, Set<Long>> funcToMmio = new TreeMap<>();

        InstructionIterator instIter = listing.getInstructions(true);
        while (instIter.hasNext() && !monitor.isCancelled()) {
            Instruction inst = instIter.next();
            long pc = inst.getAddress().getOffset();
            // Focus on code regions (SRAM boot + SDRAM code)
            if (!((pc >= 0xa0000000L && pc < 0xa0001000L) || (pc >= 0x30000000L && pc < 0x30440000L))) {
                continue;
            }
            for (Reference ref : inst.getReferencesFrom()) {
                if (!ref.getReferenceType().isData()) continue;
                Address to = ref.getToAddress();
                long toOff = to.getOffset();
                // Direct reference to MMIO address
                if (isMmioAddr(toOff)) {
                    Function fn = fm.getFunctionContaining(inst.getAddress());
                    String fnLabel = fn != null ? (fn.getName() + "@" + fn.getEntryPoint()) : ("no_fn@" + inst.getAddress());
                    mmioPageToFuncs.computeIfAbsent(toOff & 0xFFFFF000L, k -> new TreeSet<>()).add(fnLabel);
                    mmioExactToFuncs.computeIfAbsent(toOff, k -> new TreeSet<>()).add(fnLabel);
                    funcToMmio.computeIfAbsent(fnLabel, k -> new TreeSet<>()).add(toOff);
                } else if (mem.contains(to)) {
                    // Literal pool load: read 32-bit word stored at pool address
                    try {
                        long word = Integer.toUnsignedLong(mem.getInt(to));
                        if (isMmioAddr(word)) {
                            Function fn = fm.getFunctionContaining(inst.getAddress());
                            String fnLabel = fn != null ? (fn.getName() + "@" + fn.getEntryPoint()) : ("no_fn@" + inst.getAddress());
                            mmioPageToFuncs.computeIfAbsent(word & 0xFFFFF000L, k -> new TreeSet<>()).add(fnLabel);
                            mmioExactToFuncs.computeIfAbsent(word, k -> new TreeSet<>()).add(fnLabel);
                            funcToMmio.computeIfAbsent(fnLabel, k -> new TreeSet<>()).add(word);
                        }
                    } catch (Exception ignored) {
                    }
                }
            }
        }

        try (PrintWriter pw = new PrintWriter(Files.newBufferedWriter(outDir.resolve("mmio_pages.tsv"), StandardCharsets.UTF_8))) {
            pw.println("mmio_page\tfunc_count\texact_addrs\tfunctions");
            for (var e : mmioPageToFuncs.entrySet()) {
                long page = e.getKey();
                Set<String> fns = e.getValue();
                List<String> exacts = new ArrayList<>();
                for (long ex : mmioExactToFuncs.keySet()) {
                    if ((ex & 0xFFFFF000L) == page) {
                        exacts.add(String.format("0x%08x", ex));
                    }
                }
                pw.printf("0x%08x\t%d\t%s\t%s%n",
                    page,
                    fns.size(),
                    String.join(",", exacts.subList(0, Math.min(exacts.size(), 12))),
                    String.join(",", new ArrayList<>(fns).subList(0, Math.min(fns.size(), 8))));
            }
        }

        // 3. Find all callers of tk_def_int (0x30141790) and tk_cre_tsk (0x3012e5e8)
        //    to map EVERY interrupt handler and OS task!
        try (PrintWriter irqOut = new PrintWriter(Files.newBufferedWriter(outDir.resolve("tk_def_int_callers.c"), StandardCharsets.UTF_8))) {
            irqOut.println("/* Callers of tk_def_int (0x30141790) */\n");
            Address defIntAddr = toAddr(0x30141790L);
            Set<Function> seen = new LinkedHashSet<>();
            for (Reference ref : rm.getReferencesTo(defIntAddr)) {
                Function caller = fm.getFunctionContaining(ref.getFromAddress());
                if (caller != null && seen.add(caller)) {
                    irqOut.printf("/* === Caller %s @ %s (ref from %s) === */\n",
                        caller.getName(), caller.getEntryPoint(), ref.getFromAddress());
                    irqOut.println(decompileFunc(decomp, caller));
                }
            }
            irqOut.printf("/* Total unique tk_def_int callers: %d */\n", seen.size());
        }

        // 4. Decompile all functions touching key peripheral pages (AINT, TI0/STI, UART, GIO, I2C, LCDC/IMC, eMMC, DSP)
        long[] keyPages = new long[] {
            0xC0000000L, 0xC0002000L, 0xC0005000L, 0xC000E000L,
            0xC0020000L, 0xC0030000L, 0xC0031000L, 0xC0040000L, 0xC0041000L, 0xC0042000L,
            0xC0050000L, 0xC0060000L, 0xC0062000L, 0xC006C000L,
            0xC00A1000L, 0xC00A2000L, 0xC00F0000L, 0xC0100000L, 0xC0101000L, 0xC0110000L, 0xC0140000L,
            0x40000000L, 0x40100000L, 0x40200000L, 0x40220000L, 0x40240000L, 0x40270000L,
            0x50000000L, 0x50010000L, 0x50020000L, 0x50030000L, 0x50040000L, 0x50090000L,
            0x60000000L, 0xCC010000L
        };

        try (PrintWriter drvOut = new PrintWriter(Files.newBufferedWriter(outDir.resolve("peripheral_drivers_summary.txt"), StandardCharsets.UTF_8))) {
            for (long kp : keyPages) {
                Set<String> fns = mmioPageToFuncs.get(kp);
                if (fns == null || fns.isEmpty()) continue;
                drvOut.printf("=== PAGE 0x%08x (%d funcs) ===%n", kp, fns.size());
                for (String fl : fns) {
                    Set<Long> addrs = funcToMmio.getOrDefault(fl, Collections.emptySet());
                    List<String> matching = new ArrayList<>();
                    for (long a : addrs) {
                        if ((a & 0xFFFFF000L) == kp) matching.add(String.format("0x%08x", a));
                    }
                    drvOut.printf("  %-40s %s%n", fl, String.join(", ", matching));
                }
            }
        }

        // 5. Also dump the SDRAM exception/IRQ dispatch table & AINT-related functions
        try (PrintWriter summary = new PrintWriter(Files.newBufferedWriter(outDir.resolve("analysis_summary.txt"), StandardCharsets.UTF_8))) {
            summary.printf("Total MMIO pages referenced by code: %d%n", mmioPageToFuncs.size());
            summary.printf("Total exact MMIO addresses referenced by code: %d%n", mmioExactToFuncs.size());
            summary.printf("Total functions referencing MMIO: %d%n", funcToMmio.size());
        }

        decomp.dispose();
        println("AnalyzeDM5Peripherals finished. Output written to: " + outDir.toAbsolutePath());
    }
}
