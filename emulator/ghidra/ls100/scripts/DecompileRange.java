// LS100-A: decompile every function overlapping [startHex, endHex) and dump C.
// Args: <startHex> <endHex> <outdir>
// Writes one <addr>.c per function plus _summary.txt (OK/FAIL lines with the
// decompiler's error message for failures, so a Thumb failure is recorded
// with its cause instead of silently skipped).
import java.io.File;
import java.io.FileWriter;
import java.io.PrintWriter;

import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.AddressSet;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.FunctionIterator;
import ghidra.util.task.ConsoleTaskMonitor;

public class DecompileRange extends GhidraScript {
	@Override
	protected void run() throws Exception {
		String[] args = getScriptArgs();
		if (args.length < 3) {
			println("usage: DecompileRange <startHex> <endHex> <outdir>");
			return;
		}
		long start = Long.parseLong(args[0].replace("0x", ""), 16);
		long end = Long.parseLong(args[1].replace("0x", ""), 16);
		String outdir = args[2];
		new File(outdir).mkdirs();
		DecompInterface decomp = new DecompInterface();
		decomp.openProgram(currentProgram);
		PrintWriter summary = new PrintWriter(new FileWriter(outdir + "/_summary.txt"));
		java.util.Iterator<Function> it = currentProgram.getFunctionManager().getFunctionsOverlapping(
				new AddressSet(toAddr(start), toAddr(end - 1)));
		int ok = 0, fail = 0, total = 0;
		while (it.hasNext()) {
			Function f = it.next();
			total++;
			String fname = String.format("0x%08x.c", f.getEntryPoint().getOffset());
			try {
				DecompileResults res = decomp.decompileFunction(f, 30, new ConsoleTaskMonitor());
				if (res != null && res.decompileCompleted()) {
					String c = res.getDecompiledFunction().getC();
					PrintWriter out = new PrintWriter(new FileWriter(outdir + "/" + fname));
					out.println("// entry " + f.getEntryPoint() + " name " + f.getName()
							+ " bodyAddrs=" + f.getBody().getNumAddresses());
					out.println(c);
					out.close();
					summary.println("OK " + f.getEntryPoint() + " " + f.getName());
					ok++;
				} else {
					String err = res == null ? "null results" : res.getErrorMessage();
					summary.println("FAIL " + f.getEntryPoint() + " " + f.getName() + " :: " + err);
					fail++;
				}
			} catch (Exception e) {
				summary.println("EXC " + f.getEntryPoint() + " " + f.getName() + " :: " + e);
				fail++;
			}
			if (total % 50 == 0) {
				println("DecompileRange: " + total + " done, ok=" + ok + " fail=" + fail);
			}
		}
		summary.println("TOTAL functions=" + total + " ok=" + ok + " fail=" + fail);
		summary.close();
		decomp.dispose();
		println("DecompileRange: functions=" + total + " ok=" + ok + " fail=" + fail + " -> " + outdir);
	}
}
