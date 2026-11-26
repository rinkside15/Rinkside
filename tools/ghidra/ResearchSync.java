// Focused, read-only research of the flat NHL Legacy guest image.
// Run with analyzeHeadless, BinaryLoader, base 0x82000000, and -noanalysis.
// @category RinkSide
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.Instruction;
import ghidra.program.model.listing.InstructionIterator;
import java.io.PrintWriter;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;

public class ResearchSync extends GhidraScript {
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length != 1) throw new IllegalArgumentException("Supply the report output path");
        long[] entries = {0x8320e8c0L, 0x8320eca0L, 0x8320edb0L};
        DecompInterface decompiler = new DecompInterface();
        try (PrintWriter out = new PrintWriter(Files.newBufferedWriter(Path.of(args[0]), StandardCharsets.UTF_8))) {
            out.println("Static analysis only; this does not establish a runtime desync cause.");
            out.println("Input: " + currentProgram.getExecutablePath());
            out.println("Language: " + currentProgram.getLanguageID());
            out.println("Memory block start: " + currentProgram.getMemory().getBlocks()[0].getStart());
            out.println("Limitations: generic PowerPC ABI; Xbox register-save/restore helpers are not modeled.");
            out.println("Use instruction addresses and assembly to verify parameter and return-value claims.");
            decompiler.openProgram(currentProgram);
            for (long entry : entries) {
                monitor.checkCancelled();
                Address address = toAddr(entry);
                disassemble(address);
                Function function = createFunction(address, "sub_" + Long.toHexString(entry).toUpperCase());
                if (function == null) function = getFunctionAt(address);
                if (function == null) throw new IllegalStateException("No function at " + address);
                out.println("\n=== " + function.getName() + " " + function.getBody() + " ===");
                InstructionIterator instructions = currentProgram.getListing().getInstructions(function.getBody(), true);
                while (instructions.hasNext()) {
                    Instruction instruction = instructions.next();
                    out.println(instruction.getAddress() + " " + instruction);
                }
                DecompileResults result = decompiler.decompileFunction(function, 60, monitor);
                if (result.decompileCompleted()) out.println(result.getDecompiledFunction().getC());
                else out.println("DECOMPILATION INCOMPLETE: " + result.getErrorMessage());
                out.flush();
            }
        } finally {
            decompiler.dispose();
        }
    }
}
