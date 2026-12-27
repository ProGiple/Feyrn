namespace feyrn.io;

/// Cross-platform filesystem path, working-directory, project-root, and resource resolution utilities.
/// Uses the OS native path rules internally so relative paths work identically on Linux, macOS, and Windows.
*no-gc
public class Paths {
    *native class-manage rawSeparator (string) => "/";
    *native class-manage rawHome (string) => "";
    *native class-manage rawTemp (string) => "";
    *native class-manage rawRoot (string) => "";
    *native class-manage rawJoin (string) { -arg a: string; -arg b: string; return ""; }
    *native class-manage rawResolve (string) { -arg path: string; return ""; }
    *native class-manage rawRelative (string) { -arg path: string; -arg base: string; return ""; }
    *native class-manage rawParent (string) { -arg path: string; return ""; }
    *native class-manage rawFileName (string) { -arg path: string; return ""; }
    *native class-manage rawStem (string) { -arg path: string; return ""; }
    *native class-manage rawExtension (string) { -arg path: string; return ""; }
    *native public class-manage rawIsDir (bool) { -arg path: string; return false; }
    *native public class-manage rawIsFile (bool) { -arg path: string; return false; }
    *native public class-manage rawMkdirs (bool) { -arg path: string; return false; }
    *native public class-manage rawList (string[]) { -arg path: string; return new string[0]; }

    /// Native path separator (`"/"` on POSIX, `"\\"` on Windows).
    public class-manage separator (string) => rawSeparator;

    /// Current working directory of the running process.
    public class-manage cwd (string) => Process.cwd;

    /// Project root directory (walks upward looking for `props.fy` or `.git`, falling back to `cwd`).
    public class-manage root (string) => rawRoot;

    /// User home directory (`$HOME` on POSIX, `%USERPROFILE%` on Windows).
    public class-manage home (string) => rawHome;

    /// System temporary directory.
    public class-manage temp (string) => rawTemp;

    /// Joins two path segments using OS-native rules and normalizes separators.
    public class-manage join (string) {
        -arg a: string;
        -arg b: string;
        return rawJoin <- a, b;
    }

    /// Joins an array of path segments in order using OS-native rules.
    public class-manage joinAll (string) {
        -arg parts: string[];
        if parts.len == 0 => return "";
        acc: string = parts[0];
        for i in 1 ..< parts.len => acc = rawJoin <- acc, parts[i];
        return acc;
    }

    /// Resolves a path to its canonical absolute form.
    public class-manage resolve (string) {
        -arg path: string;
        return rawResolve <- path;
    }

    /// Computes `path` relative to `base` (defaults to current working directory).
    public class-manage relative (string) {
        -arg path: string;
        -arg base: string = "";
        return rawRelative <- path, base;
    }

    /// Returns the parent directory of `path`.
    public class-manage parentDir (string) {
        -arg path: string;
        return rawParent <- path;
    }

    /// Returns the final component (file or directory name) of `path`.
    public class-manage fileName (string) {
        -arg path: string;
        return rawFileName <- path;
    }

    /// Returns the file name without its last extension.
    public class-manage stem (string) {
        -arg path: string;
        return rawStem <- path;
    }

    /// Returns the file extension including the leading dot (e.g. `".txt"`).
    public class-manage extension (string) {
        -arg path: string;
        return rawExtension <- path;
    }

    /// Changes the current working directory to `dir`.
    public class-manage cd (bool) {
        -arg dir: string;
        return Process.setCwd <- dir;
    }

    /// Changes the current working directory to the detected project root (`props.fy` / `.git`).
    public class-manage cdRoot (bool) => Process.setCwd <- rawRoot;

    /// Resolves a resource path under `<projectRoot>/resources/<relPath>` (falling back to `<cwd>/resources/<relPath>`).
    public class-manage resource (string) {
        -arg relPath: string;
        cand1: string = rawJoin <- (rawJoin <- rawRoot, "resources"), relPath;
        if rawIsFile <- cand1 => return cand1;
        cand2: string = rawJoin <- (rawJoin <- Process.cwd, "resources"), relPath;
        if rawIsFile <- cand2 => return cand2;
        return cand1;
    }

    /// Reads the entire contents of a resource file as UTF-8 text.
    public class-manage readResource (string~) {
        -arg relPath: string;
        f = new File <- (resource <- relPath);
        return f.readAll;
    }
}
