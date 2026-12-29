// Recover function entries from corroborated seeds and decoded direct calls.
// @category DM5
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.*;

import ghidra.app.cmd.disassemble.ArmDisassembleCommand;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.symbol.*;

public class RecoverDM5 extends GhidraScript {
    private record Entry(boolean thumb, String evidence) {}

    private final NavigableMap<Address, Entry> entries = new TreeMap<>();
    private final AddressSet code = new AddressSet();
    private int rejected;

    private boolean isThumb(Address addr) {
        var mode = currentProgram.getProgramContext().getValue(currentProgram.getRegister("TMode"), addr, false);
        return mode != null && mode.intValue() == 1;
    }

    private void decode(AddressSet arm, AddressSet thumb) {
        if (!arm.isEmpty()) {
            var command = new ArmDisassembleCommand(arm, code, false);
            boolean ok = command.applyTo(currentProgram, monitor);
            println("ARM decode: " + ok + " " + command.getStatusMsg() + " bytes " +
                command.getDisassembledAddressSet().getNumAddresses());
        }
        if (!thumb.isEmpty()) {
            var command = new ArmDisassembleCommand(thumb, code, true);
            boolean ok = command.applyTo(currentProgram, monitor);
            println("Thumb decode: " + ok + " " + command.getStatusMsg() + " bytes " +
                command.getDisassembledAddressSet().getNumAddresses());
        }
    }

    private void queue(Address address, Entry entry, AddressSet arm, AddressSet thumb) {
        var inst = getInstructionAt(address);
        if (inst != null && isThumb(address) == entry.thumb()) {
            entries.putIfAbsent(address, entry);
        }
        else if (getInstructionContaining(address) == null) {
            entries.putIfAbsent(address, entry);
            (entry.thumb() ? thumb : arm).add(address);
        }
        else {
            rejected++;
        }
    }

    private AddressSet bodyAt(Address entry, AddressSet owned) throws Exception {
        AddressSet body = new AddressSet();
        Deque<Address> pending = new ArrayDeque<>();
        pending.add(entry);
        while (!pending.isEmpty()) {
            monitor.checkCancelled();
            Address address = pending.pop();
            if (body.contains(address) || owned.contains(address) ||
                (!address.equals(entry) && entries.containsKey(address))) {
                continue;
            }
            Instruction inst = getInstructionAt(address);
            if (inst == null || !code.contains(address)) {
                continue;
            }
            body.addRange(address, inst.getMaxAddress());
            if (inst.getFallThrough() != null) {
                pending.push(inst.getFallThrough());
            }
            if (inst.getFlowType().isJump()) {
                for (Address target : inst.getFlows()) {
                    pending.push(target);
                }
            }
        }
        return body;
    }

    @Override
    public void run() throws Exception {
        var memory = currentProgram.getMemory();
        var ram = toAddr(0x30000000L);
        var data = toAddr(0x304316e0L);
        var boot = toAddr(0xa0000000L);
        if (memory.getBlock(boot) == null) {
            var first = memory.getBlock(toAddr(0x2ffff000L));
            memory.split(first, ram);
            memory.moveBlock(first, boot, monitor);
            first.setName("boot_image");
            first.setWrite(false);
            memory.split(memory.getBlock(ram), data);
            memory.getBlock(ram).setName("sdram_code");
            memory.getBlock(data).setName("sdram_data");
            memory.getBlock(data).setExecute(false);
            memory.getBlock(ram).setExecute(true);
            first.setExecute(true);
        }
        else if (!memory.getBlock("sdram_data").getStart().equals(data)) {
            var extension = memory.getBlock("sdram_data");
            memory.split(extension, data);
            extension.setExecute(true);
            memory.join(memory.getBlock("sdram_code"), extension);
            memory.getBlock(data).setName("sdram_data");
        }
        code.addRange(ram, data.previous());
        code.addRange(boot, boot.add(0xdab));

        var manager = currentProgram.getFunctionManager();
        var evidence = currentProgram.getUsrPropertyManager().getStringPropertyMap("DM5 Entry Evidence");
        if (evidence == null) {
            evidence = currentProgram.getUsrPropertyManager().createStringPropertyMap("DM5 Entry Evidence");
        }
        AddressSet owned = new AddressSet();
        var functions = manager.getFunctions(true);
        while (functions.hasNext()) {
            var function = functions.next();
            Address entry = function.getEntryPoint();
            entries.put(entry, new Entry(isThumb(entry), evidence.getString(entry)));
            owned.add(function.getBody());
        }
        boolean initial = entries.isEmpty();
        AddressSet arm = new AddressSet();
        AddressSet thumb = new AddressSet();
        AddressSet lateArm = new AddressSet();
        AddressSet lateThumb = new AddressSet();
        Map<Address, Entry> late = new TreeMap<>();
        var seedRows = getScriptArgs().length == 0 ? List.of("address") :
            Files.readAllLines(Path.of(getScriptArgs()[0]));
        for (String row : seedRows.subList(1, seedRows.size())) {
            String[] fields = row.split("\t");
            Address address = toAddr(Long.parseUnsignedLong(fields[0], 16));
            Entry entry = new Entry(fields[1].equals("T"), fields[2]);
            if (entry.evidence().equals("adjacent-return") || entry.evidence().equals("pointer")) {
                late.put(address, entry);
            }
            else {
                queue(address, entry, arm, thumb);
            }
        }
        // The hardware vector block is a list of entry stubs, not one function.
        if (initial) {
            for (int offset = 0; offset < 0x20; offset += 4) {
                arm.add(ram.add(offset));
            }
        }
        decode(arm, thumb);
        expandCalls();
        for (var item : late.entrySet()) {
            queue(item.getKey(), item.getValue(), lateArm, lateThumb);
        }
        decode(lateArm, lateThumb);
        expandCalls();

        int beforePrune = entries.size();
        entries.entrySet().removeIf(e -> getInstructionAt(e.getKey()) == null ||
                                          isThumb(e.getKey()) != e.getValue().thumb());
        println("Rejected mismatched or undecoded entries: " + (beforePrune - entries.size() + rejected));
        for (var item : entries.entrySet()) {
            Address entry = item.getKey();
            if (manager.getFunctionAt(entry) != null) {
                continue;
            }
            AddressSet body = bodyAt(entry, owned);
            if (!body.isEmpty()) {
                manager.createFunction(null, entry, body, SourceType.ANALYSIS);
                evidence.add(entry, item.getValue().evidence());
                owned.add(body);
            }
        }
        println("Functions: " + manager.getFunctionCount() +
            ", owned instruction bytes: " + owned.getNumAddresses());
    }

    private void expandCalls() throws Exception {
        for (int round = 1; ; round++) {
            monitor.checkCancelled();
            AddressSet arm = new AddressSet();
            AddressSet thumb = new AddressSet();
            int previous = entries.size();
            var iterator = currentProgram.getListing().getInstructions(code, true);
            while (iterator.hasNext()) {
                var inst = iterator.next();
                if (!inst.getFlowType().isCall() || inst.getFlowType().isComputed()) {
                    continue;
                }
                for (Reference reference : inst.getReferencesFrom()) {
                    if (!reference.getReferenceType().isCall()) {
                        continue;
                    }
                    Address target = reference.getToAddress();
                    if (!code.contains(target) || entries.containsKey(target)) {
                        continue;
                    }
                    String mnemonic = inst.getMnemonicString().toLowerCase(Locale.ROOT);
                    boolean thumbTarget = isThumb(inst.getAddress()) ^ mnemonic.startsWith("blx");
                    queue(target, new Entry(thumbTarget, "decoded-call"), arm, thumb);
                }
            }
            println("Call pass " + round + ": " + (entries.size() - previous) + " new entries");
            if (entries.size() == previous) {
                return;
            }
            decode(arm, thumb);
        }
    }
}
