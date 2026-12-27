namespace feyrn.core;

/// Project artifact kind configured inside `props.fy`.
*no-gc
public enum ProjectKind {
    App;
    Library;
    Plugin;
    Workspace;
}

/// Dependency resolution scope for `Dependency` entries inside `props.fy`.
*no-gc
public enum DependencyScope {
    COMPILE;
    SHADE;
    COMPILE_ONLY;
    RUNTIME_ONLY;
    TEST;
    PLUGIN;
}

/// Unified local or remote dependency descriptor constructed in `props.fy` via `new Dependency { ... }`.
*no-gc
public frame Dependency {
    public field path: string = "";
    public field url: string = "";
    public field ref: string = "";
    public field subpath: string = "";
    public field scope: DependencyScope = DependencyScope.COMPILE;
    public field transitive: bool = true;
    public field optional: bool = false;
    public field version: string = "";
    public field exclude: string = "";
}

/// Plugin descriptor constructed in `props.fy` via `new Plugin { ... }`.
*no-gc
public frame Plugin {
    public field path: string = "";
    public field url: string = "";
    public field ref: string = "";
    public field version: string = "";
    public field enabled: bool = true;
}

/// External package repository descriptor constructed in `props.fy` via `new Repository { ... }`.
*no-gc
public frame Repository {
    public field url: string = "";
    public field name: string = "";
    public field trusted: bool = false;
}

/// Native shared library descriptor constructed in `props.fy` via `new NativeLib { ... }`.
*no-gc
public frame NativeLib {
    public field path: string = "";
    public field os: string = "all";
    public field arch: string = "all";
}
