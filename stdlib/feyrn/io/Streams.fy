namespace feyrn.io;

/// Polymorphic text input source (files, in-memory buffers, stdin, etc.).
*no-gc
public contract InputChannel {
    contract this public Closeable;

    embody readAll (string);
    embody isEnd (bool);
    embody close (none);
}

/// Polymorphic text output destination (files, in-memory buffers, stdout, etc.).
*no-gc
public contract OutputChannel {
    contract this public Closeable, Flushable;

    embody writeText (none) { -arg text: string; }
    embody flush (none);
    embody close (none);
}

/// In-memory `InputChannel` backed by a `string` buffer.
*no-gc
public class TextBufferIn {
    contract this public InputChannel;

    field buffer: string = "";
    field eof: bool = false;

    constructor {
        -arg text: string = "";
        buffer = text;
        eof = text.len == 0;
    }

    public override readAll (string) {
        if eof => return "";
        eof = true;
        out: string = buffer;
        buffer = "";
        return out;
    }

    public override isEnd (bool) => eof;
    public override close { eof = true; }
}

/// In-memory `OutputChannel` that captures all written text for inspection or testing.
*no-gc
public class TextBufferOut {
    contract this public OutputChannel;

    field buffer: string = "";

    constructor {}

    public override writeText {
        -arg text: string;
        buffer = buffer + text;
    }

    public override flush {}
    public override close {}

    public toString (string) => buffer;
    public clear { buffer = ""; }
}

/// `InputChannel` that reads UTF-8 text from a file path or `File`.
*no-gc
public class FileInput {
    contract this public InputChannel;

    field targetPath: string = "";
    field eof: bool = false;

    constructor {
        -arg path: string;
        targetPath = path;
    }

    constructor {
        -arg file: File;
        targetPath = file.path;
    }

    public override readAll (string) {
        if eof => return "";
        eof = true;
        f = new File <- targetPath;
        try {
            return f.readAll;
        } else {
            return "";
        }
    }

    public override isEnd (bool) => eof;
    public override close { eof = true; }
}

/// `OutputChannel` that writes UTF-8 text to a file path or `File`.
/// When `append` is `false`, only the first write truncates the file; subsequent writes append seamlessly.
*no-gc
public class FileOutput {
    contract this public OutputChannel;

    field targetPath: string = "";
    field appendMode: bool = false;
    field initialized: bool = false;

    constructor {
        -arg path: string;
        -arg append: bool = false;
        targetPath = path;
        appendMode = append;
    }

    constructor {
        -arg file: File;
        -arg append: bool = false;
        targetPath = file.path;
        appendMode = append;
    }

    public override writeText {
        -arg text: string;
        f = new File <- targetPath;
        if !initialized && !appendMode {
            initialized = true;
            try {
                f.write <- text;
            }
            return;
        }
        initialized = true;
        try {
            f.append <- text;
        }
    }

    public override flush {}
    public override close {}
}

/// `InputChannel` backed by standard input (`stdin`).
*no-gc
public class StdInput {
    contract this public InputChannel;

    field eof: bool = false;

    constructor {}

    public override readAll (string) {
        line: string = Console.readLine;
        return line;
    }

    public override isEnd (bool) => eof;
    public override close { eof = true; }
}

/// `OutputChannel` backed by standard output (`stdout`).
*no-gc
public class StdOutput {
    contract this public OutputChannel;

    constructor {}

    public override writeText {
        -arg text: string;
        Console.log <- text;
    }

    public override flush {}
    public override close {}
}

/// Convenience accessors for standard I/O channels (`StdIO.input`, `StdIO.output`).
*no-gc
public class StdIO {
    public class-manage input (StdInput) => new StdInput;
    public class-manage output (StdOutput) => new StdOutput;
}

/// High-level `Console`-style writer targeting any `OutputChannel`, `File`, or file path.
*no-gc
public class StreamWriter {
    contract this public Closeable, Flushable;

    field sink: OutputChannel;

    constructor {
        -arg sink: OutputChannel;
        this.sink = sink;
    }

    constructor {
        -arg file: File;
        -arg append: bool = false;
        this.sink = new FileOutput <- file, append;
    }

    constructor {
        -arg path: string;
        -arg append: bool = false;
        this.sink = new FileOutput <- path, append;
    }

    public write { -arg value: string; sink.writeText <- value; }
    public print { -arg value: string; sink.writeText <- value; }
    public writeln { -arg value: string = ""; sink.writeText <- (value + "\n"); }
    public println { -arg value: string = ""; sink.writeText <- (value + "\n"); }
    public log { -arg value: string = ""; sink.writeText <- (value + "\n"); }
    public override flush { sink.flush; }
    public override close { sink.close; }
}
