// Apply reviewed names, inventory the listing, and export C-like pseudocode.
// @category DM5
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.util.*;
import java.util.concurrent.*;
import java.util.zip.GZIPOutputStream;

import ghidra.app.decompiler.DecompInterface;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.SourceType;

public class ExportDM5 extends GhidraScript {
    private record Result(String code, String error) {}
    private record Name(String mode, String symbol, String evidence) {}

    private boolean isThumb(Address address) {
        var mode = currentProgram.getProgramContext().getValue(
            currentProgram.getRegister("TMode"), address, false);
        return mode != null && mode.intValue() == 1;
    }

    private String fileOffset(Address address) {
        long value = address.getOffset();
        return String.format("%06x", value >= 0xa0000000L ?
            value - 0xa0000000L : value - 0x2ffff000L);
    }

    private Result decompile(DecompInterface worker, Function function) {
        var result = worker.decompileFunction(function, 12, monitor);
        if (result.isTimedOut() && !monitor.isCancelled()) {
            result = worker.decompileFunction(function, 30, monitor);
        }
        if (result.decompileCompleted() && result.getDecompiledFunction() != null) {
            return new Result(result.getDecompiledFunction().getC(), "");
        }
        return new Result(null, Objects.toString(result.getErrorMessage(), "Unknown decompiler error").replaceAll("\\s+", " ").trim());
    }

    private Map<Address, Name> readNames(Path path) throws IOException {
        Map<Address, Name> names = new TreeMap<>();
        for (String line : Files.readAllLines(path).stream().skip(1).toList()) {
            String[] fields = line.split("\t", 5);
            Address address = toAddr(Long.parseUnsignedLong(fields[0], 16));
            if (names.put(address, new Name(fields[2], fields[3], fields[4])) != null) {
                throw new IOException("Duplicate name entry " + address);
            }
        }
        return names;
    }

    private List<Function> applyNames(Map<Address, Name> names, Path directory) throws Exception {
        var manager = currentProgram.getFunctionManager();
        try (var status = new PrintWriter(Files.newBufferedWriter(directory.resolve("named-status.tsv")))) {
            status.println("address\tname\tstatus");
            for (var item : names.entrySet()) {
                Address address = item.getKey();
                Name name = item.getValue();
                Function function = manager.getFunctionAt(address);
                if (function == null || isThumb(address) != name.mode().equals("T")) {
                    status.printf("%s\t%s\tmissing function or mode mismatch%n", address, name.symbol());
                    continue;
                }
                function.setName(name.symbol(), SourceType.USER_DEFINED);
                function.setComment(name.evidence());
                status.printf("%s\t%s\tapplied%n", address, name.symbol());
            }
        }
        List<Function> functions = new ArrayList<>();
        manager.getFunctions(true).forEachRemaining(functions::add);
        return functions;
    }

    private void inventory(List<Function> functions, Path directory) throws IOException {
        AddressSet owned = new AddressSet();
        for (Function function : functions) {
            owned.add(function.getBody());
        }
        var listing = currentProgram.getListing();
        AddressSet decoded = new AddressSet();
        try (var details = new PrintWriter(new GZIPOutputStream(
                Files.newOutputStream(directory.resolve("instruction-ranges.tsv.gz"))),
                false, StandardCharsets.UTF_8)) {
            details.println("address\tfile_offset\tlength\tmode\tfunction");
            var instructions = listing.getInstructions(true);
            Address previous = null;
            Address start = null;
            Address currentOwner = null;
            boolean mode = false;
            while (instructions.hasNext()) {
                Instruction instruction = instructions.next();
                Address address = instruction.getAddress();
                boolean thumb = isThumb(address);
                Function function = currentProgram.getFunctionManager().getFunctionContaining(address);
                Address owner = function == null ? null : function.getEntryPoint();
                if (previous == null || !address.equals(previous.next()) ||
                        !Objects.equals(currentOwner, owner) || thumb != mode) {
                    if (previous != null) {
                        details.printf("%s\t%s\t%d\t%s\t%s%n", start, fileOffset(start),
                            previous.subtract(start) + 1, mode ? "T" : "A",
                            currentOwner == null ? "" : currentOwner.toString());
                    }
                    start = address;
                    mode = thumb;
                    currentOwner = owner;
                }
                previous = instruction.getMaxAddress();
                decoded.addRange(address, previous);
            }
            if (previous != null) {
                details.printf("%s\t%s\t%d\t%s\t%s%n", start, fileOffset(start),
                    previous.subtract(start) + 1, mode ? "T" : "A",
                    currentOwner == null ? "" : currentOwner.toString());
            }
            if (details.checkError()) {
                throw new IOException("Could not write instruction ranges");
            }
        }
        var functionInstructions = owned.intersect(decoded);
        var blocks = currentProgram.getMemory().getBlocks();
        try (var metrics = new PrintWriter(Files.newBufferedWriter(directory.resolve("coverage.tsv")))) {
            metrics.println("block\tstart\tend\tbytes\tdecoded_bytes\tfunction_bytes");
            for (var block : blocks) {
                var span = new AddressSet(block.getStart(), block.getEnd());
                metrics.printf("%s\t%s\t%s\t%d\t%d\t%d%n", block.getName(), block.getStart(),
                    block.getEnd(), block.getSize(), decoded.intersect(span).getNumAddresses(),
                    functionInstructions.intersect(span).getNumAddresses());
            }
        }
    }

    private String fallbackDisassembly(Function function, String error) {
        var output = new StringBuilder();
        output.append("/* Decompile failed: ").append(error.replace("*/", "* /")).append("\n");
        var instructions = currentProgram.getListing().getInstructions(function.getBody(), true);
        while (instructions.hasNext()) {
            var instruction = instructions.next();
            output.append(instruction.getAddress()).append("  ")
                .append(instruction.toString().replace("*/", "* /")).append('\n');
        }
        return output.append("*/").toString();
    }

    private void export(List<Function> functions, Path directory) throws Exception {
        var evidence = currentProgram.getUsrPropertyManager().getStringPropertyMap("DM5 Entry Evidence");
        int workers = Math.max(1, Math.min(6, Runtime.getRuntime().availableProcessors()));
        var executor = Executors.newFixedThreadPool(workers);
        var slots = new ArrayBlockingQueue<DecompInterface>(workers);
        for (int i = 0; i < workers; i++) {
            var worker = new DecompInterface();
            worker.toggleCCode(true);
            worker.toggleSyntaxTree(false);
            if (!worker.openProgram(currentProgram)) {
                throw new IOException("Decompiler could not open " + currentProgram.getName());
            }
            slots.add(worker);
        }
        int successes = 0;
        int namedCount = 0;
        try (var all = new PrintWriter(new GZIPOutputStream(
                Files.newOutputStream(directory.resolve("decompiled-all.c.gz"))),
                false, StandardCharsets.UTF_8);
             var named = new PrintWriter(Files.newBufferedWriter(directory.resolve("decompiled-named.c")));
             var index = new PrintWriter(Files.newBufferedWriter(directory.resolve("functions.tsv")))) {
            String intro = "/* Olympus DM5 v1.51. Ghidra pseudocode for inspection. */";
            all.println(intro);
            named.println(intro);
            index.println("address\tfile_offset\tmode\tname\tbody_bytes\tevidence\tdecompile\tdetail");
            int batch = 192;
            for (int start = 0; start < functions.size(); start += batch) {
                monitor.checkCancelled();
                var group = functions.subList(start, Math.min(start + batch, functions.size()));
                List<Future<Result>> pending = new ArrayList<>();
                for (Function function : group) {
                    pending.add(executor.submit(() -> {
                        DecompInterface worker = slots.take();
                        try {
                            return decompile(worker, function);
                        }
                        finally {
                            slots.add(worker);
                        }
                    }));
                }
                for (int i = 0; i < group.size(); i++) {
                    Function function = group.get(i);
                    Address address = function.getEntryPoint();
                    Result result = pending.get(i).get();
                    String source = evidence.getString(address);
                    boolean success = result.code() != null;
                    String header = String.format("/* %s @ %s, file +0x%s, %s */",
                        function.getName(), address, fileOffset(address), isThumb(address) ? "Thumb" : "ARM");
                    String content = success ? result.code() :
                        fallbackDisassembly(function, result.error());
                    all.println(header);
                    all.println(content);
                    if (function.getSymbol().getSource() == SourceType.USER_DEFINED) {
                        named.println(header);
                        named.println(content);
                        namedCount++;
                    }
                    if (success) {
                        successes++;
                    }
                    index.printf("%s\t%s\t%s\t%s\t%d\t%s\t%s\t%s%n",
                        address, fileOffset(address), isThumb(address) ? "T" : "A",
                        function.getName(), function.getBody().getNumAddresses(), source == null ? "" : source,
                        success ? "ok" : "failed", result.error());
                }
                if (start % (batch * 10) == 0) {
                    println("Decompiled " + Math.min(start + batch, functions.size()) + "/" + functions.size());
                }
            }
            if (all.checkError() || named.checkError() || index.checkError()) {
                throw new IOException("Could not write decompilation output");
            }
        }
        finally {
            executor.shutdownNow();
            if (executor.awaitTermination(15, TimeUnit.SECONDS)) {
                slots.forEach(DecompInterface::dispose);
            }
        }
        println("Completed decompilation for " + successes + "/" + functions.size() +
            " functions, with " + namedCount + " named entries");
    }

    private void annotateUpdateData() throws Exception {
        long[] stringOffsets = {
            0x3b510, 0x1c7440, 0x1c7518, 0x1c76f4, 0x1c7718, 0x1c7790, 0x1c77ec,
            0x1c7a28, 0x1c7a44, 0x1ad64, 0x1b478, 0x1b4a4, 0xda8fac
        };
        for (long offset : stringOffsets) {
            Address address = toAddr(0x2ffff000L + offset);
            int length = 0;
            while (length < 256 && getByte(address.add(length)) != 0) {
                length++;
            }
            if (length == 0 || length == 256) {
                continue;
            }
            var span = new AddressSet(address, address.add(length));
            if (!currentProgram.getListing().getInstructions(span, true).hasNext() &&
                    getDataAt(address) == null) {
                createAsciiString(address, length + 1);
            }
        }

        Map<Long, String> symbols = Map.of(
            0x30da8cecL, "update_worker_task_id",
            0x30da8e7cL, "update_request_flag_id",
            0x30da8e80L, "update_completion_flag_id",
            0x30da7f84L, "update_worker_task_descriptor",
            0x30daafa0L, "update_worker_started");
        for (var symbol : symbols.entrySet()) {
            var address = toAddr(symbol.getKey());
            if (currentProgram.getSymbolTable().getGlobalSymbol(symbol.getValue(), address) == null) {
                currentProgram.getSymbolTable().createLabel(
                    address, symbol.getValue(), SourceType.USER_DEFINED);
            }
        }
    }

    @Override
    public void run() throws Exception {
        var directory = Path.of(getScriptArgs()[0]);
        annotateUpdateData();
        var functions = applyNames(readNames(directory.resolve("names.tsv")), directory);
        inventory(functions, directory);
        if (getScriptArgs().length == 1) {
            export(functions, directory);
        }
    }
}
