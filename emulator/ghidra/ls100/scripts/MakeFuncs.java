import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
public class MakeFuncs extends GhidraScript {
  @Override protected void run() throws Exception {
    for (String a : getScriptArgs()) {
      Address addr = toAddr(Long.parseLong(a.replace("0x",""),16));
      disassemble(addr);
      createFunction(addr, null);
    }
  }
}
