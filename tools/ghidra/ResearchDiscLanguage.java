// Static companion study of the existing guest dump, not a decrypted ISO import.
// @category RinkSide
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.InstructionIterator;
import ghidra.program.model.listing.Instruction;
import java.io.PrintWriter;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;

public class ResearchDiscLanguage extends GhidraScript {
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length != 1) throw new IllegalArgumentException("Supply report path");
        long[] entries = {0x826F2EC8L, 0x826F53D0L, 0x8299F578L, 0x82967FA0L, 0x82AAD2C8L, 0x82E54710L, 0x82E54558L};
        DecompInterface decompiler = new DecompInterface();
        try (PrintWriter out = new PrintWriter(Files.newBufferedWriter(Path.of(args[0]), StandardCharsets.UTF_8))) {
            out.println("STATIC OBSERVATIONS OF EXISTING RUNTIME DUMP. Correspondence to unmodified ISO is unproven.");
            out.println("Input: " + currentProgram.getExecutablePath());
            out.println("Language: " + currentProgram.getLanguageID());
            out.println("Generic PowerPC ABI: verify decompiler arguments against assembly; Xbox helpers are not modeled.");
            decompiler.openProgram(currentProgram);
            for (long entry : entries) {
                monitor.checkCancelled();
                Address address = toAddr(entry);
                disassemble(address);
                Function function = getFunctionAt(address);
                if (function == null) function = createFunction(address, "sub_" + Long.toHexString(entry).toUpperCase());
                if (function == null) throw new IllegalStateException("No function at " + address);
                out.println("\n=== " + function.getName() + " " + function.getBody() + " ===");
                InstructionIterator instructions = currentProgram.getListing().getInstructions(function.getBody(), true);
                while (instructions.hasNext()) {
                    Instruction instruction = instructions.next();
                    out.println(instruction.getAddress() + " " + instruction);
                }
                DecompileResults result = decompiler.decompileFunction(function, 60, monitor);
                if (!result.decompileCompleted()) throw new IllegalStateException(result.getErrorMessage());
                out.println(result.getDecompiledFunction().getC());
                out.flush();
            }
        } finally { decompiler.dispose(); }
    }
}
