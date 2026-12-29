namespace feyrn.core;

/// Metadata handle for a `.far` module dynamically linked into the running VM.
public class LoadedModule {
    public field path: string = "";
    public field name: string = "";
    public field version: string = "";
    public field entry: string = "";
    public field classNames: string[] = new string[0];

    constructor {
        -arg modPath: string;
        -arg modName: string;
        -arg modVersion: string;
        -arg modEntry: string;
        -arg modClasses: string[];
        path = modPath;
        name = modName;
        version = modVersion;
        entry = modEntry;
        classNames = modClasses;
    }

    public findClass (Class<any>?) {
        -arg nameOrFqn: string;
        return Types.forName <- nameOrFqn;
    }

    public classes (Class<any>[]) {
        out: Class<any>[] = new Class<any>[classNames.len];
        count: int = 0;
        for i in 0 ..< classNames.len {
            c: Class<any>? = Types.forName <- classNames[i];
            if c != null {
                out[count] = c;
                count = count + 1;
            }
        }
        if count == out.len => return out;
        trimmed: Class<any>[] = new Class<any>[count];
        for j in 0 ..< count => trimmed[j] = out[j];
        return trimmed;
    }
}

/// Dynamic runtime loader for compiled `.far` plugin/module archives (e.g. game server plugins, extensions).
public class PluginLoader {
    *native class-manage rawLoadFar (string[]) {
        -arg farPath: string;
        return new string[0];
    }

    *native class-manage rawListFars (string[]) {
        -arg dirPath: string;
        return new string[0];
    }

    /// Loads and links `classes.fbc` from a `.far` archive directly into the running VM.
    /// Returns `null` if the archive cannot be opened or linked.
    public class-manage loadFar (LoadedModule?) {
        -arg farPath: string;
        raw: string[] = rawLoadFar <- farPath;
        if raw.len < 3 => return null;
        clsCount: int = raw.len - 3;
        clsNames: string[] = new string[clsCount];
        for i in 0 ..< clsCount => clsNames[i] = raw[i + 3];
        return new LoadedModule <- farPath, raw[0], raw[1], raw[2], clsNames;
    }

    /// Loads and links every `.far` archive found in `dirPath`.
    public class-manage loadDirectory (LoadedModule[]) {
        -arg dirPath: string;
        files: string[] = rawListFars <- dirPath;
        tmp: LoadedModule[] = new LoadedModule[files.len];
        loaded: int = 0;
        for i in 0 ..< files.len {
            m: LoadedModule? = loadFar <- files[i];
            if m != null {
                tmp[loaded] = m;
                loaded = loaded + 1;
            }
        }
        if loaded == tmp.len => return tmp;
        out: LoadedModule[] = new LoadedModule[loaded];
        for j in 0 ..< loaded => out[j] = tmp[j];
        return out;
    }
}
