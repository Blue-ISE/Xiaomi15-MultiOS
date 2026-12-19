/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

// Thin adapter over the already cached upstream google-smali/dexlib2 libraries.
import java.io.*;
import java.nio.file.*;
import java.util.*;
import java.util.regex.*;
import com.android.tools.smali.baksmali.BaksmaliOptions;
import com.android.tools.smali.baksmali.Adaptors.ClassDefinition;
import com.android.tools.smali.baksmali.formatter.BaksmaliWriter;
import com.android.tools.smali.dexlib2.*;
import com.android.tools.smali.dexlib2.iface.*;
import com.android.tools.smali.dexlib2.immutable.ImmutableDexFile;
import com.android.tools.smali.smali.*;

public class SharedCapacitySmali {
    static final Set<String> TARGETS = Set.of(
        "Lcom/android/server/usage/StorageStatsService;",
        "Lcom/android/server/StorageManagerService;");
    // Both pinned ROMs carry DEX 039. API 28 selects that exact format.
    static final Opcodes OPCODES = Opcodes.forApi(28);

    static String render(ClassDef definition) throws Exception {
        BaksmaliOptions options = new BaksmaliOptions();
        options.apiLevel = 28;
        options.parameterRegisters = true;
        options.localsDirective = false;
        options.sequentialLabels = true;
        options.debugInfo = true;
        options.accessorComments = false;
        StringWriter output = new StringWriter();
        ClassDefinition writer = new ClassDefinition(options, definition);
        writer.writeTo(new BaksmaliWriter(output));
        if (writer.hadValidationErrors()) throw new IOException("invalid class: " + definition.getType());
        return output.toString();
    }

    static String semanticText(ClassDef definition) throws Exception {
        // DEX permits omission of trailing default-valued static initializers.
        // DexPool legitimately rewrites explicit encoded defaults to omissions.
        String text = render(definition);
        Matcher matches = Pattern.compile("(?m)^(\\.field (?=[^\\n]*\\bstatic\\b)[^\\n]*):([^ \\n]+) = ([^\\n]+)$").matcher(text);
        StringBuffer result = new StringBuffer();
        while (matches.find()) {
            String type = matches.group(2), value = matches.group(3);
            boolean zero = (type.equals("Z") && value.equals("false"))
                || (List.of("B", "S", "I").contains(type) && value.equals("0x0"))
                || (type.equals("J") && value.equals("0x0L"))
                || (type.equals("F") && value.equals("0.0f"))
                || (type.equals("D") && value.equals("0.0"))
                || (type.equals("C") && value.equals("'\\u0000'"))
                || ((type.startsWith("L") || type.startsWith("[")) && value.equals("null"));
            matches.appendReplacement(result, Matcher.quoteReplacement(zero
                ? matches.group(1) + ":" + type : matches.group()));
        }
        matches.appendTail(result);
        return result.toString();
    }

    static void targets(DexFile dex, Path output) throws Exception {
        Files.createDirectories(output);
        for (ClassDef definition : dex.getClasses()) {
            if (TARGETS.contains(definition.getType())) {
                Path destination = output.resolve(definition.getType().substring(1,
                    definition.getType().length() - 1) + ".smali");
                Files.createDirectories(destination.getParent());
                Files.writeString(destination, render(definition));
                System.out.println("TARGET " + definition.getType());
            }
        }
    }

    public static void main(String[] args) throws Exception {
        if (args.length < 3) throw new IllegalArgumentException("inspect JAR DIR | merge JAR ENTRY SMALI_DIR OUTDEX | verify OLDDEX NEWDEX DIR");
        if (args[0].equals("inspect")) {
            var container = DexFileFactory.loadDexContainer(new File(args[1]), OPCODES);
            for (String entry : container.getDexEntryNames()) {
                DexFile dex = container.getEntry(entry).getDexFile();
                for (ClassDef c : dex.getClasses()) if (TARGETS.contains(c.getType()))
                    System.out.println("ENTRY " + entry + " " + c.getType());
                targets(dex, Path.of(args[2], entry));
            }
        } else if (args[0].equals("merge")) {
            if (args.length != 5) throw new IllegalArgumentException("merge argument count");
            var container = DexFileFactory.loadDexContainer(new File(args[1]), OPCODES);
            DexFile original = container.getEntry(args[2]).getDexFile();
            Path patchDex = Path.of(args[4] + ".target.dex");
            SmaliOptions options = new SmaliOptions();
            options.apiLevel = 28;
            options.jobs = 1;
            options.outputDexFile = patchDex.toString();
            options.verboseErrors = true;
            if (!Smali.assemble(options, args[3])) throw new IOException("upstream smali failed");
            DexFile patch = DexFileFactory.loadDexFile(patchDex.toFile(), OPCODES);
            Map<String, ClassDef> changes = new HashMap<>();
            for (ClassDef c : patch.getClasses()) {
                if (!TARGETS.contains(c.getType())) throw new IOException("unexpected patch class");
                changes.put(c.getType(), c);
            }
            if (changes.isEmpty()) throw new IOException("empty class patch");
            List<ClassDef> classes = new ArrayList<>();
            int replaced = 0;
            for (ClassDef c : original.getClasses()) {
                ClassDef replacement = changes.remove(c.getType());
                classes.add(replacement == null ? c : replacement);
                if (replacement != null) replaced++;
            }
            if (!changes.isEmpty()) throw new IOException("patch class absent from source");
            DexFileFactory.writeDexFile(args[4], new ImmutableDexFile(original.getOpcodes(), classes));
            System.out.println("MERGED classes=" + classes.size() + " replaced=" + replaced);
        } else if (args[0].equals("verify")) {
            if (args.length != 4) throw new IllegalArgumentException("verify argument count");
            DexFile original = DexFileFactory.loadDexFile(args[1], OPCODES);
            DexFile candidate = DexFileFactory.loadDexFile(args[2], OPCODES);
            Map<String, ClassDef> after = new HashMap<>();
            for (ClassDef c : candidate.getClasses()) after.put(c.getType(), c);
            int checked = 0;
            for (ClassDef c : original.getClasses()) {
                ClassDef result = after.remove(c.getType());
                if (result == null) throw new IOException("class disappeared: " + c.getType());
                if (!TARGETS.contains(c.getType())) {
                    if (!semanticText(c).equals(semanticText(result))) {
                        Files.createDirectories(Path.of(args[3]));
                        Files.writeString(Path.of(args[3], "unexpected-before.smali"), render(c));
                        Files.writeString(Path.of(args[3], "unexpected-after.smali"), render(result));
                        throw new IOException("untargeted class changed: " + c.getType());
                    }
                    checked++;
                }
            }
            if (!after.isEmpty()) throw new IOException("unexpected classes added");
            targets(candidate, Path.of(args[3]));
            System.out.println("VERIFIED unchanged_classes=" + checked);
        } else throw new IllegalArgumentException("unknown command");
    }
}
