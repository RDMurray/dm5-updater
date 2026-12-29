// Recover case targets for the ARM compiler's byte-table switch helper.
// @category DM5
import java.util.*;
import ghidra.app.cmd.disassemble.ArmDisassembleCommand;
import ghidra.app.decompiler.DecompInterface;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.data.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.pcode.JumpTable;
import ghidra.program.model.symbol.*;

public class RecoverDM5Switches extends GhidraScript {
    private record Table(Address call, Address start, Address end,
                         List<Address> cases, Function owner) {}

    private AddressSet recoverCaseBodies(Function owner, Collection<Address> roots) throws Exception {
        var manager = currentProgram.getFunctionManager();
        var body = new AddressSet();
        Deque<Address> queue = new ArrayDeque<>(roots);
        while (!queue.isEmpty()) {
            monitor.checkCancelled();
            Address address = queue.pop();
            if (body.contains(address)) {
                continue;
            }
            Function other = manager.getFunctionContaining(address);
            if (other != null && !other.equals(owner)) {
                continue;
            }
            Instruction instruction = getInstructionAt(address);
            if (instruction == null) {
                continue;
            }
            body.addRange(address, instruction.getMaxAddress());
            if (instruction.getFallThrough() != null) {
                queue.push(instruction.getFallThrough());
            }
            if (instruction.getFlowType().isJump()) {
                Collections.addAll(queue, instruction.getFlows());
            }
        }
        return body;
    }

    @Override
    public void run() throws Exception {
        var listing = currentProgram.getListing();
        var manager = currentProgram.getFunctionManager();
        var memory = currentProgram.getMemory();
        var helperEntry = toAddr(0x3013651cL);
        var helper = manager.getFunctionAt(helperEntry);
        byte[] signature = HexFormat.of().parseHex(
            "01c05ee50c0053e10330de370c30de2783c08ee01cff2fe1");
        if (helper == null || !Arrays.equals(signature, getBytes(helperEntry, signature.length))) {
            throw new IllegalStateException("Unexpected byte-table helper at " + helperEntry);
        }
        helper.setCallFixup("switch8_r3");

        var code = new AddressSet(memory.getBlock("sdram_code").getStart(),
            memory.getBlock("sdram_code").getEnd());
        var tables = new ArrayList<Table>();
        var tableBytes = new AddressSet();
        var references = currentProgram.getReferenceManager();
        for (var iterator = references.getReferencesTo(helperEntry); iterator.hasNext(); ) {
            var reference = iterator.next();
            Address call = reference.getFromAddress();
            Instruction instruction = getInstructionAt(call);
            Function owner = manager.getFunctionContaining(call);
            if (instruction == null || owner == null || !reference.getReferenceType().isCall() ||
                instruction.getLength() != 4 || !instruction.getMnemonicString().equalsIgnoreCase("blx")) {
                continue;
            }
            var mode = currentProgram.getProgramContext().getValue(
                currentProgram.getRegister("TMode"), call, false);
            if (mode == null || mode.intValue() != 1) {
                continue;
            }
            Address start = call.add(4);
            int count = Byte.toUnsignedInt(getByte(start));
            Address end = start.add(count + 1);
            var span = new AddressSet(start, end);
            var previous = listing.getDefinedDataAt(start);
            if (previous != null && previous.getDataType() instanceof Array &&
                previous.getLength() == count + 2) {
                continue;
            }
            if (count == 0 || !code.contains(span) || manager.getFunctions(span, true).hasNext()) {
                continue;
            }
            var cases = new ArrayList<Address>();
            for (int index = 0; index <= count; index++) {
                int offset = Byte.toUnsignedInt(getByte(start.add(index + 1)));
                Address target = start.add(2L * offset);
                if (!code.contains(target) || target.compareTo(end) <= 0) {
                    cases.clear();
                    break;
                }
                cases.add(target);
            }
            if (!cases.isEmpty()) {
                tables.add(new Table(call, start, end, cases, owner));
                tableBytes.add(span);
            }
        }

        var seeds = new AddressSet();
        Map<Function, Set<Address>> owners = new LinkedHashMap<>();
        for (Table table : tables) {
            var span = new AddressSet(table.start(), table.end());
            listing.clearCodeUnits(table.start(), table.end(), false, monitor);
            listing.createData(table.start(),
                new ArrayDataType(ByteDataType.dataType, (int) span.getNumAddresses(), 1));
            var call = getInstructionAt(table.call());
            call.setFallThrough(null);
            var destinations = new LinkedHashSet<>(table.cases());
            for (Address target : destinations) {
                seeds.add(target);
                references.addMemoryReference(table.call(), target, RefType.COMPUTED_JUMP,
                    SourceType.ANALYSIS, Reference.MNEMONIC);
            }
            new JumpTable(table.call(), new ArrayList<>(destinations), true, 0)
                .writeOverride(table.owner());
            owners.computeIfAbsent(table.owner(), ignored -> new LinkedHashSet<>())
                .addAll(destinations);
        }

        if (seeds.isEmpty()) {
            println("No additional byte jump tables");
            return;
        }
        var command = new ArmDisassembleCommand(seeds, code.subtract(tableBytes), true);
        command.applyTo(currentProgram, monitor);
        for (var item : owners.entrySet()) {
            var owner = item.getKey();
            var body = owner.getBody().subtract(tableBytes);
            var extended = body.union(recoverCaseBodies(owner, item.getValue()));
            owner.setBody(extended);
        }
        println("Restored " + tables.size() + " byte jump tables in " + owners.size() +
            " functions and decoded " + command.getDisassembledAddressSet().getNumAddresses() + " bytes");

        var driver = manager.getFunctionAt(toAddr(0x300361e2L));
        if (driver != null) {
            var decompiler = new DecompInterface();
            try {
                decompiler.openProgram(currentProgram);
                var result = decompiler.decompileFunction(driver, 15, monitor);
                if (result.decompileCompleted()) {
                    var c = result.getDecompiledFunction().getC();
                    println("Storage driver case recovery: " +
                        (c.contains("switch (") ? "switch present" : "inspect decompiler output") +
                        ", " + c.lines().count() + " pseudocode lines");
                }
                else {
                    println("Storage driver decompile: " + result.getErrorMessage());
                }
            }
            finally {
                decompiler.dispose();
            }
        }
    }
}
