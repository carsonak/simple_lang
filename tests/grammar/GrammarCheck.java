import java.io.BufferedReader;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import org.antlr.v4.runtime.BaseErrorListener;
import org.antlr.v4.runtime.CharStream;
import org.antlr.v4.runtime.CharStreams;
import org.antlr.v4.runtime.CommonTokenStream;
import org.antlr.v4.runtime.RecognitionException;
import org.antlr.v4.runtime.Recognizer;

/**
 * Batch ANTLR4 parser driver for verifying docs/simple_lang.g4 and docs/simple_lang_lexer.g4
 * against a manifest of (expectation, label, path) entries in a single JVM process.
 */
public final class GrammarCheck {
    private static final class RecordingListener extends BaseErrorListener {
        private String firstError;

        @Override
        public void syntaxError(
                Recognizer<?, ?> recognizer,
                Object offendingSymbol,
                int line,
                int charPositionInLine,
                String msg,
                RecognitionException e) {
            if (firstError == null) {
                firstError = line + ":" + (charPositionInLine + 1) + ": " + msg;
            }
        }

        String error() {
            return firstError;
        }
    }

    private static String parseFile(Path path) throws IOException {
        CharStream input = CharStreams.fromPath(path, StandardCharsets.UTF_8);
        RecordingListener listener = new RecordingListener();
        simple_lang_lexer lexer = new simple_lang_lexer(input);
        lexer.removeErrorListeners();
        lexer.addErrorListener(listener);
        CommonTokenStream tokens = new CommonTokenStream(lexer);
        simple_lang parser = new simple_lang(tokens);
        parser.removeErrorListeners();
        parser.addErrorListener(listener);
        parser.program();
        return listener.error();
    }

    public static void main(String[] args) throws Exception {
        if (args.length != 1) {
            System.err.println("usage: GrammarCheck <manifest-path>");
            System.exit(2);
        }
        Path manifest = Path.of(args[0]);
        List<String> failures = new ArrayList<>();
        int checked = 0;
        try (BufferedReader reader = Files.newBufferedReader(manifest, StandardCharsets.UTF_8)) {
            String line;
            while ((line = reader.readLine()) != null) {
                if (line.isEmpty()) {
                    continue;
                }
                String[] parts = line.split("\t", 3);
                if (parts.length != 3) {
                    throw new IllegalArgumentException("bad manifest line: " + line);
                }
                String expect = parts[0];
                String label = parts[1];
                Path file = Path.of(parts[2]);
                String error = parseFile(file);
                checked++;
                if (expect.equals("accept") && error != null) {
                    failures.add("UNEXPECTED REJECT " + label + " -> " + error);
                } else if (expect.equals("reject") && error == null) {
                    failures.add("UNEXPECTED ACCEPT " + label);
                }
            }
        }
        if (!failures.isEmpty()) {
            for (String f : failures) {
                System.err.println(f);
            }
            System.err.println(failures.size() + " failures out of " + checked + " inputs");
            System.exit(1);
        }
        System.out.println("grammar check passed: " + checked + " inputs verified");
    }
}
