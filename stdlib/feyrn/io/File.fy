namespace feyrn.io;

/// Checked exception thrown on filesystem open, read, write, or delete failures.
*no-gc
public class IOException {
    parent this public CheckedException;

    constructor {
        -arg msg: string = "IOException";
        construct CheckedException <- msg;
    }
}

*native
/// Deterministic `scoped` reader for streaming text from a file on disk.
/// Implements `Closeable` and automatically closes the underlying file descriptor in its `destructor`.
*no-gc
public scoped class FileReader {
    contract this public Closeable;
    
    public read (string~) {
        -arg maxBytes: int = 4096;
        return "";
    }

    public readAll (string~) => "";

    public close {}
    destructor {}
}

*native
/// Deterministic `scoped` writer for writing or appending UTF-8 text to a file on disk.
/// Implements `Closeable` and `Flushable`, releasing the OS handle automatically on scope exit.
*no-gc
public scoped class FileWriter {
    contract this public Closeable, Flushable;
    public write (bool~) {
        -arg data: string;
        return true;
    }

    public append (bool~) {
        -arg data: string;
        return true;
    }

    public writeln (bool~) {
        -arg data: string = "";
        return write <- (data + "\n");
    }

    public log (bool~) {
        -arg data: string = "";
        return write <- (data + "\n");
    }

    public flush {}
    public close {}
    destructor {}
}

*native
/// Represents a filesystem path handle with convenience methods to query existence/size, navigate relative paths, read/write text, or open readers/writers.
*no-gc
public scoped class File {
    constructor {
        -arg path: string;
    }

    /// Returns a `File` pointing to the current working directory.
    public class-manage cwd (File) => new File <- Paths.cwd;

    /// Returns a `File` pointing to the detected project root (`props.fy` / `.git`).
    public class-manage root (File) => new File <- Paths.root;

    /// Returns a `File` pointing to the user's home directory.
    public class-manage home (File) => new File <- Paths.home;

    /// Returns a `File` pointing to the system temporary directory.
    public class-manage temp (File) => new File <- Paths.temp;

    /// Constructs a `File` by joining path segments with OS-native separators.
    public class-manage of (File) {
        -arg parts: string[];
        return new File <- (Paths.joinAll <- parts);
    }

    /// Returns a `File` pointing to a resource under `<projectRoot>/resources/<relPath>`.
    public class-manage resource (File) {
        -arg relPath: string;
        return new File <- (Paths.resource <- relPath);
    }

    public path (string) => "";
    public absolutePath (string) => Paths.resolve <- path;
    public name (string) => Paths.fileName <- path;
    public stem (string) => Paths.stem <- path;
    public extension (string) => Paths.extension <- path;
    public child (File) { -arg childName: string; return new File <- (Paths.join <- path, childName); }
    public parentFile (File) => new File <- (Paths.parentDir <- path);
    public exists (bool) => false;
    public isDir (bool) => Paths.rawIsDir <- path;
    public isFile (bool) => Paths.rawIsFile <- path;
    public mkdirs (bool) => Paths.rawMkdirs <- path;
    public list (string[]) => Paths.rawList <- path;
    public size (long~) => 0L;
    public readAll (string~) => "";
    public write (bool~) { -arg content: string; return true; }
    public append (bool~) { -arg content: string; return true; }
    public appendLine (bool~) { -arg line: string; return append <- (line + "\n"); }
    public remove (bool~) => true;
    public openReader (FileReader~) => new FileReader;
    public openWriter (FileWriter~) { -arg append: bool = false; return new FileWriter; }
    public openAppender (FileWriter~) => openWriter <- true;
    destructor {}
}

*native
/// Buffered text writer supporting `Console`-like `log`, `write`, `writeln`, `print`, `println`, `flush`, and deterministic `close` in its `destructor`.
*no-gc
public scoped class PrintWriter {
    contract this public Closeable, Flushable;
    constructor {
        -arg path: string;
        -arg append: bool = false;
    }

    constructor {
        -arg file: File;
        -arg append: bool = false;
    }

    public print { -arg value: any; }
    public println { -arg value: any = ""; }
    public write { -arg value: any; }
    public writeln { -arg value: any = ""; }
    public log { -arg value: any = ""; }
    public flush {}
    public close {}
    destructor {}
}

*native
/// Token-based and line-based text scanner implementing `Iterator<string>` and `Closeable`.
/// Can scan an in-memory string, a `File`, stdin, or any `InputChannel` via `Scanner.from`.
*no-gc
public scoped class Scanner {
    contract this public Iterator<string>, Closeable;
    constructor {
        -arg source: string = "";
        -arg fromFile: bool = false;
    }

    constructor {
        -arg file: File;
    }

    /// Creates a `Scanner` reading from standard input (`stdin`).
    public class-manage stdin (Scanner) => new Scanner;

    /// Creates a `Scanner` from any polymorphic `InputChannel` (e.g. `FileInput`, `TextBufferIn`).
    public class-manage from (Scanner) {
        -arg channel: InputChannel;
        data: string = channel.readAll;
        return new Scanner <- data, false;
    }

    public hasNext (bool) => false;
    public next (string) => "";
    public nextLine (string) => "";
    public nextInt (int) => 0;
    public nextLong (long) => 0L;
    public nextDouble (double) => 0.0;
    public nextBool (bool) => false;
    public close {}
    destructor {}
}
