namespace feyrn.core;

/// Target kinds to which a Feyrn `*mark` can be restricted via `*applicate`.
*no-gc
public enum Application {
    CLASS;
    FRAME;
    CONTRACT;
    ENUM;
    MARK;
    MARK_PROCESSOR;
    FIELD;
    METHOD;
    PARAM;
    GENERIC_PARAM;
    VAR;
    LOOP;
    STMT;
    TYPE_DECL;
    ANY;
}

/// Restricts which AST targets (`Application` values) a mark may be applied to.
*applicate <- Application.MARK
public mark Applicate {
    field targets: Application[];
}

/// Allows a mark to be applied multiple times to the same target and enables batch processor execution.
*applicate <- Application.MARK
public mark Repeatable {}

/// Retains a mark's metadata at runtime for inspection via `Class` reflection.
*applicate <- Application.MARK
public mark Runtime {}

/// Controls execution priority ordering between multiple mark processors (lower values run first).
*applicate <- Application.MARK, Application.MARK_PROCESSOR
public mark Order {
    field priority: int;
}

/// Disables garbage collection within the annotated class or method, defaulting local variables to `scoped`.
*applicate <- Application.TYPE_DECL, Application.METHOD
public mark NoGc {}

/// Indicates that a stdlib class or method is implemented natively by the Feyrn VM runtime.
*applicate <- Application.TYPE_DECL, Application.METHOD
public mark Native {}

/// Marks an exception class, local variable, or method as requiring explicit handling in `try` or `T~` propagation.
*applicate <- Application.CLASS, Application.VAR, Application.METHOD
public mark CheckRequire {}

/// Packs frame bit-fields (`bit[N]`, `sbit[N]`, `bool`, integers) linearly with zero padding.
*applicate <- Application.FRAME
public mark Packed {}

/// Generates boilerplate data-class helpers (such as field setters) on the annotated class, frame, or enum.
*applicate <- Application.CLASS, Application.FRAME, Application.ENUM
public mark Data {}

/// Requests generation of a constructor accepting all fields of the annotated class, frame, or enum.
*applicate <- Application.CLASS, Application.FRAME, Application.ENUM
public mark AllArgsConstructor {}

/// Generates `set<FieldName>` mutator methods for non-`lock` fields on the target field, class, frame, or enum.
*applicate <- Application.FIELD, Application.CLASS, Application.FRAME, Application.ENUM
public mark Setter {}

/// Generates `get<FieldName>` accessor methods for fields on the target field, class, frame, or enum.
*applicate <- Application.FIELD, Application.CLASS, Application.FRAME, Application.ENUM
public mark Getter {}

/// Marks a generic type parameter as covariant (producer-only).
*applicate <- Application.GENERIC_PARAM
public mark Out {}

/// Marks a generic type parameter as contravariant (consumer-only).
*applicate <- Application.GENERIC_PARAM
public mark In {}

/// Enforces exact arity matching when unpacking tuples into variables.
*applicate <- Application.VAR, Application.STMT
public mark FullSplit {}

/// Configures a method or parameter to execute on an asynchronous worker thread.
*applicate <- Application.METHOD, Application.PARAM
public mark AsyncThread {
    field executor: any = null;
}

/// Automatically forwards matching `provided` context variables from caller to callee.
*applicate <- Application.METHOD
public mark AutoProviding {}

/// Enables debug tracing metadata for the annotated declaration or statement.
*applicate <- Application.TYPE_DECL, Application.METHOD, Application.STMT
*runtime
public mark Debug {}

/// Associates a method with a project `props.fy` configuration path.
*applicate <- Application.METHOD
public mark Props {
    field path: string;
}

/// Marks a declaration as a static utility container (automatically `lock` and `class-manage`).
*applicate <- Application.TYPE_DECL, Application.METHOD, Application.FIELD, Application.STMT, Application.VAR
public mark Utility {}

/// Disables static infinite-loop rejection for an intentional daemon or event loop.
*applicate <- Application.LOOP, Application.METHOD
public mark AllowInfinite {}

/// Restricts a declaration (class, frame, contract, method, or field) to specific target operating systems.
*applicate <- Application.TYPE_DECL, Application.METHOD, Application.FIELD
public mark Target {
    field os: TargetOS[];
}

/// Capability effect categories used with `*effects` for static effect checking.
public enum Effect {
    IO;
    NET;
    DB;
    THREAD;
    NATIVE;
    STATE;
}

/// Marks a zero-argument method as an executable unit test discovered by `fy test`.
*applicate <- Application.METHOD
*runtime
public mark Test {
    field name: string = "";
}

/// Marks a parameterized method as a property-based test executed with edge-case inputs by `fy test`.
*applicate <- Application.METHOD
*runtime
public mark Property {
    field trials: int = 25;
}

/// Statically forbids side effects (IO, NET, DB, THREAD, and global `class-manage` mutation).
*applicate <- Application.METHOD
*runtime
public mark Pure {}

/// Declares the exact set of side effects (`Effect[]`) that a method is permitted to perform.
*applicate <- Application.METHOD
*runtime
public mark Effects {
    field allow: Effect[];
}

/// Bypasses `Prototype` interception for this concrete method, even inside `Prototype.wrapDeep`.
*applicate <- Application.METHOD
*runtime
public mark NoIntercept {}
