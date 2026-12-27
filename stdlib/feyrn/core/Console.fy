namespace feyrn.core;

/// Standard console I/O utility for writing lines or formatted text to stdout and reading typed tokens from stdin.
/// Backed by native VM host calls; `log` appends a newline while `print` writes without a trailing newline.
*native
*no-gc
public class Console {
    /// Writes `value` to standard output followed by a newline character.
    /// *param value: any — value to print (automatically formatted via `toString`)
    /// *show Console.log <- "Hello, Feyrn!";
    public class-manage lock log {
        lock -arg value: any;
    }

    /// Writes `value` to standard output without appending a newline.
    /// *param value: any — value to print
    /// *show Console.print <- "Progress: 50%";
    public class-manage lock print {
        lock -arg value: any;
    }

    /// Reads the next whitespace-delimited token from standard input.
    /// *returns string — input token
    /// *show word = Console.read;
    public class-manage read (string) => "";

    /// Reads an entire line (up to newline) from standard input.
    /// *returns string — line text without trailing newline
    /// *show line = Console.readLine;
    public class-manage readLine (string) => "";

    /// Reads and parses a 32-bit signed integer from standard input.
    /// *returns int — parsed integer value
    /// *show n = Console.readInt;
    public class-manage readInt (int) => 0;

    /// Reads and parses a 64-bit signed integer from standard input.
    /// *returns long — parsed long value
    public class-manage readLong (long) => 0L;

    /// Reads and parses a 64-bit floating-point number from standard input.
    /// *returns double — parsed double value
    public class-manage readDouble (double) => 0.0;

    /// Reads and parses a boolean (`true` / `false`) from standard input.
    /// *returns bool — parsed boolean value
    public class-manage readBool (bool) => false;
}
