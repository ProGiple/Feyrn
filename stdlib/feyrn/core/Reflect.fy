namespace feyrn.core;

/// Visibility access modifier levels supported in Feyrn (`PUBLIC`, `PRIVATE`, `PROTECTED`, `PACKAGE_PROTECTED`, `PROJECT_PROTECTED`, `API_PROTECTED`).
*no-gc
public enum Access {
    PUBLIC;
    PRIVATE;
    PROTECTED;
    PACKAGE_PROTECTED;
    PROJECT_PROTECTED;
    API_PROTECTED;
}

/// Three-color memory classification (`SAFE`, `SCOPED`, `MANUAL`, `ARENA`, `VALUE`).
*no-gc
public enum MemoryColor {
    VALUE;
    SAFE;
    SCOPED;
    MANUAL;
    ARENA;
    BORROW_LINK;
}

/// Execution condition for `defer` blocks (`ALWAYS`, `EXCEPTION`, `RETURN`).
*no-gc
public enum DeferKind {
    ALWAYS;
    RETURN;
    EXCEPTION;
}

/// Compilation and execution backend mode configured in `props.fy` (`VM`, `JIT`, `AOT`).
*no-gc
public enum TargetMode {
    VM;
    JIT;
    AOT;
}

/// Program entry-point (`startProgram`) return status / runtime request.
*no-gc
public enum ProgramRequest {
    NONE;
    OK;
    EXIT_OK;
    EXIT_ERROR;
    RESTART;
    KEEP_ALIVE;
    RELOAD_CONFIG;
}

/// Marker base contract implemented by all Feyrn `*mark` types.
public contract Mark {}

/// Shared read-only reflection base contract for both compile-time `CompileTarget` and runtime reflection targets.
*no-gc
public contract ReflectTarget {
    embody name (string);
    embody markCount (int);
    embody hasMark (bool) {
        -arg markName: string;
    }
    embody hasMark (bool) {
        -arg markType: Class<any>;
    }
    embody getMark (Mark?) {
        -arg markName: string;
    }
    embody getMark (Mark?) {
        -arg markType: Class<any>;
    }
    embody getMarks (Mark[]);
    embody getMarks (Mark[]) {
        -arg markType: Class<any>;
    }
}

/// Shared read-only metadata contract describing a method parameter (`type`, `memoryColor`, `isLink`, `isProvided`).
*no-gc
public contract ParamMeta {
    contract this public ReflectTarget;

    embody type (Class<any>);
    embody typeName (string);
    embody memoryColor (MemoryColor);
    embody isLock (bool);
    embody isLink (bool);
    embody isProvided (bool);
    embody hasDefault (bool);
}

/// Shared read-only metadata contract describing a class or frame field (`type`, `access`, `memoryColor`, `isChain`).
*no-gc
public contract FieldMeta {
    contract this public ReflectTarget;

    embody ownerClass (Class<any>);
    embody type (Class<any>);
    embody typeName (string);
    embody access (Access);
    embody memoryColor (MemoryColor);
    embody isLock (bool);
    embody isEmbody (bool);
    embody isClassManage (bool);
    embody isChain (bool);
    embody hasInitializer (bool);
}

/// Shared read-only metadata contract describing a method signature (`returnType`, `params`, `access`, `isLazy`).
*no-gc
public contract MethodMeta {
    contract this public ReflectTarget;

    embody ownerClass (Class<any>);
    embody returnType (Class<any>);
    embody returnTypeName (string);
    embody access (Access);
    embody unifier (string);
    embody paramCount (int);
    embody params (ParamMeta[]);
    embody isLock (bool);
    embody isEmbody (bool);
    embody isClassManage (bool);
    embody isNoGc (bool);
    embody isAsync (bool);
    embody isLazy (bool);
    embody isConstructor (bool);
    embody isDestructor (bool);
}

/// Shared read-only metadata contract describing a type (`fqn`, `fields`, `methods`, `isClass`, `isFrame`, `isContract`, `isUnion`).
*no-gc
public contract TypeMeta {
    contract this public ReflectTarget;

    embody fqn (string);
    embody namespaceName (string);
    embody access (Access);
    embody fields (FieldMeta[]);
    embody methods (MethodMeta[]);
    embody constructors (MethodMeta[]);
    embody parents (TypeMeta[]);
    embody contracts (TypeMeta[]);
    embody fieldCount (int);
    embody methodCount (int);
    embody hasField (bool) {
        -arg fieldName: string;
    }
    embody hasMethod (bool) {
        -arg methodName: string;
    }
    embody getField (FieldMeta?) {
        -arg fieldName: string;
    }
    embody getMethod (MethodMeta?) {
        -arg methodName: string;
    }
    embody getMethods (MethodMeta[]) {
        -arg methodName: string;
    }
    embody isFrame (bool);
    embody isContract (bool);
    embody isEnum (bool);
    embody isSealed (bool);
    embody isAbstract (bool);
    embody isPacked (bool);
    embody isLock (bool);
    embody isNoGc (bool);
    embody isPrimitive (bool);
    embody sizeOf (int);
}

*no-gc
public lock class RuntimeParam {
    contract this public ParamMeta;

    public override name (string) => "";
    public override markCount (int) => 0;
    public override hasMark (bool) { -arg markName: string; return false; }
    public override hasMark (bool) { -arg markType: Class<any>; return false; }
    public override getMark (Mark?) { -arg markName: string; return null; }
    public override getMark (Mark?) { -arg markType: Class<any>; return null; }
    public override getMarks (Mark[]) => [];
    public override getMarks (Mark[]) { -arg markType: Class<any>; return []; }

    public override type (Class<any>) => classOf(none);
    public override typeName (string) => "";
    public override memoryColor (MemoryColor) => MemoryColor.SAFE;
    public override isLock (bool) => false;
    public override isLink (bool) => false;
    public override isProvided (bool) => false;
    public override hasDefault (bool) => false;
}

*no-gc
public lock class RuntimeField {
    contract this public FieldMeta;

    public override name (string) => "";
    public override markCount (int) => 0;
    public override hasMark (bool) { -arg markName: string; return false; }
    public override hasMark (bool) { -arg markType: Class<any>; return false; }
    public override getMark (Mark?) { -arg markName: string; return null; }
    public override getMark (Mark?) { -arg markType: Class<any>; return null; }
    public override getMarks (Mark[]) => [];
    public override getMarks (Mark[]) { -arg markType: Class<any>; return []; }

    public override ownerClass (Class<any>) => classOf(none);
    public override type (Class<any>) => classOf(none);
    public override typeName (string) => "";
    public override access (Access) => Access.PUBLIC;
    public override memoryColor (MemoryColor) => MemoryColor.SAFE;
    public override isLock (bool) => false;
    public override isEmbody (bool) => false;
    public override isClassManage (bool) => false;
    public override isChain (bool) => false;
    public override hasInitializer (bool) => false;
    public getValue (any?) { -arg target: any; return null; }
    public setValue (bool) { -arg target: any; -arg value: any?; return false; }
    public getString (string) { -arg target: any; return ""; }
    public setString (bool) { -arg target: any; -arg value: string; return false; }
    public getArg (Arg) { -arg target: any?; return Arg.nullArg; }
    public setArg (bool) { -arg target: any?; -arg value: Arg; return false; }
    public isEnumConstant (bool) => false;
}

*no-gc
public lock class RuntimeMethod {
    contract this public MethodMeta;

    public override name (string) => "";
    public override markCount (int) => 0;
    public override hasMark (bool) { -arg markName: string; return false; }
    public override hasMark (bool) { -arg markType: Class<any>; return false; }
    public override getMark (Mark?) { -arg markName: string; return null; }
    public override getMark (Mark?) { -arg markType: Class<any>; return null; }
    public override getMarks (Mark[]) => [];
    public override getMarks (Mark[]) { -arg markType: Class<any>; return []; }

    public override ownerClass (Class<any>) => classOf(none);
    public override returnType (Class<any>) => classOf(none);
    public override returnTypeName (string) => "";
    public override access (Access) => Access.PUBLIC;
    public override unifier (string) => "0";
    public override paramCount (int) => 0;
    public override params (RuntimeParam[]) => [];
    public override isLock (bool) => false;
    public override isEmbody (bool) => false;
    public override isClassManage (bool) => false;
    public override isNoGc (bool) => false;
    public override isAsync (bool) => false;
    public override isLazy (bool) => false;
    public override isConstructor (bool) => false;
    public override isDestructor (bool) => false;
    public isGeneric (bool) => false;
    public typeArguments (Class<any>[]) => [];
    public newInstance (any?) { -arg args: any[]; return null; }
    public invoke (any?) { -arg target: any?; -arg args: any[] = []; return null; }
    public invokeStr (any?) { -arg target: any?; -arg arg0: string; return null; }
    public invokeReturnStr (string) { -arg target: any?; -arg args: any[] = []; return ""; }
    public invokeArgs (Arg) { -arg target: any?; -arg args: Arg[]; return Arg.nullArg; }
}

*no-gc
public lock class Class<T> {
    contract this public TypeMeta;

    public override name (string) => "";
    public override markCount (int) => 0;
    public override hasMark (bool) { -arg markName: string; return false; }
    public override hasMark (bool) { -arg markType: Class<any>; return false; }
    public override getMark (Mark?) { -arg markName: string; return null; }
    public override getMark (Mark?) { -arg markType: Class<any>; return null; }
    public override getMarks (Mark[]) => [];
    public override getMarks (Mark[]) { -arg markType: Class<any>; return []; }

    public override fqn (string) => "";
    public override namespaceName (string) => "";
    public override access (Access) => Access.PUBLIC;
    public override fields (RuntimeField[]) => [];
    public override methods (RuntimeMethod[]) => [];
    public override constructors (RuntimeMethod[]) => [];
    public override parents (Class<any>[]) => [];
    public override contracts (Class<any>[]) => [];
    public override fieldCount (int) => 0;
    public override methodCount (int) => 0;
    public override hasField (bool) { -arg fieldName: string; return false; }
    public override hasMethod (bool) { -arg methodName: string; return false; }
    public override getField (RuntimeField?) { -arg fieldName: string; return null; }
    public override getMethod (RuntimeMethod?) { -arg methodName: string; return null; }
    public override getMethods (RuntimeMethod[]) { -arg methodName: string; return []; }
    public override isFrame (bool) => false;
    public override isContract (bool) => false;
    public override isEnum (bool) => false;
    public override isSealed (bool) => false;
    public override isAbstract (bool) => false;
    public override isPacked (bool) => false;
    public override isLock (bool) => false;
    public override isNoGc (bool) => false;
    public override isPrimitive (bool) => false;
    public override sizeOf (int) => 0;

    public nullable (Class<any>) => this;
    public array (Class<any>) => this;
    public exceptional (Class<any>) => this;
    public exact (Class<any>) => this;
    public or (Class<any>) { -arg other: Class<any>; return this; }
    public atPhase (Class<any>) { -arg phaseNames: string[]; return this; }

    public isNullable (bool) => false;
    public isArray (bool) => false;
    public isExceptional (bool) => false;
    public isExact (bool) => false;
    public isUnion (bool) => false;
    public isTuple (bool) => false;
    public isPhased (bool) => false;
    public innerType (Class<any>?) => null;
    public elementTypes (Class<any>[]) => [];
    public equals (bool) { -arg other: Class<any>; return false; }

    public fieldsWithMark (RuntimeField[]) { -arg markType: Class<any>; return []; }
    public methodsWithMark (RuntimeMethod[]) { -arg markType: Class<any>; return []; }
    public newInstance (T?) => null;
    public getConstructor (RuntimeMethod?) { -arg paramTypes: Class<any>[]; return null; }
    public hasDefaultConstructor (bool) => false;
    public allocateInstance (T?) => null;
    public newInstanceWith (T?) { -arg args: Arg[]; return null; }
    public destructorMethod (RuntimeMethod?) => null;
    public hasDestructor (bool) => false;
    public isAssignableFrom (bool) { -arg other: Class<any>; return false; }
    public isInstance (bool) { -arg obj: any?; return false; }
    public enumConstants (string[]) => [];
    public permittedSubclasses (Class<any>[]) => [];
    public typeArguments (Class<any>[]) => [];
    public rawType (Class<any>) => this;
    public isGeneric (bool) => false;
    public declaredFields (RuntimeField[]) => [];
    public declaredMethods (RuntimeMethod[]) => [];
    public declaredConstructors (RuntimeMethod[]) => [];
    public isPrototype (bool) => false;

    /// Creates a dynamic runtime prototype implementing this contract or extending this abstract class,
    /// dispatching every abstract/virtual method call to `handler.invoke(call)`.
    /// Returns `null` if this type is not a `contract` or `abstract class`.
    public newPrototype (T?) {
        -arg handler: PrototypeHandler;
        return null;
    }
}

/// Unified runtime argument / boxed value for prototypes and reflection.
*no-gc
public lock class Arg {
    public class-manage of (Arg) {
        -arg value: any?;
        return new Arg;
    }
    public class-manage nullArg (Arg) => new Arg;

    public type (Class<any>) => classOf(none);
    public isNull (bool) => true;
    public asInt (int) => 0;
    public asDouble (double) => 0.0;
    public asBool (bool) => false;
    public asString (string) => "";
    public asObject (any?) => null;
    public toString (string) => "null";
    public name (string) => "";
    public index (int) => -1;
    public param (RuntimeParam?) => null;
    public isLock (bool) => false;
    public isLink (bool) => false;
    public hasMark (bool) { -arg markName: string; return false; }
    public getMark (Mark?) { -arg markName: string; return null; }
}

/// Describes a single intercepted method invocation on a `Prototype`.
*no-gc
public lock class MethodCall {
    public method (RuntimeMethod) => new RuntimeMethod;
    public args (Arg[]) => [];
    public argCount (int) => 0;
    public arg (Arg?) {
        -arg index: int;
        return null;
    }
    public arg (Arg?) {
        -arg name: string;
        return null;
    }
    public hasArg (bool) {
        -arg name: string;
        return false;
    }
    public target (any?) => null;
    public proxy (any?) => null;
    public invoke (Arg) => Arg.nullArg;
    public invokeWith (Arg) {
        -arg newArgs: Arg[];
        return Arg.nullArg;
    }
}

*no-gc
public lambda-contract PrototypeHandler {
    embody invoke (any?) {
        -arg call: MethodCall;
    }
}

/// Dynamic runtime prototype / interceptor supporting concrete classes, `abstract class`, and `contract`.
*no-gc
public class Prototype<T> {
    public onCallMethod (any?) {
        -arg call: MethodCall;
        return call.invoke;
    }

    public class-manage wrap<U> (U) {
        -arg target: U;
        -arg handler: PrototypeHandler || Prototype<U>;
        return target;
    }

    public class-manage wrapDeep<U> (U) {
        -arg target: U;
        -arg handler: PrototypeHandler || Prototype<U>;
        return target;
    }

    public class-manage of<U> (U) {
        -arg handler: PrototypeHandler || Prototype<U>;
        return null as U;
    }

    public class-manage ofDeep<U> (U) {
        -arg handler: PrototypeHandler || Prototype<U>;
        return null as U;
    }

    public class-manage isPrototype (bool) {
        -arg obj: any?;
        return false;
    }

    public class-manage unwrap<U> (U) {
        -arg obj: U;
        return obj;
    }

    public class-manage unwrapAll<U> (U) {
        -arg obj: U;
        return obj;
    }

    public class-manage handler (any?) {
        -arg obj: any?;
        return null;
    }
}

/// Dynamic array creation and element access (analog of `java.lang.reflect.Array`).
*no-gc
public lock class ReflectArray {
    public class-manage newArray<T> (T[]) {
        -arg elemType: Class<T>;
        -arg length: int;
        return [];
    }
    public class-manage length (int) {
        -arg arr: any;
        return 0;
    }
    public class-manage get (Arg) {
        -arg arr: any;
        -arg index: int;
        return Arg.nullArg;
    }
    public class-manage set (bool) {
        -arg arr: any;
        -arg index: int;
        -arg value: Arg;
        return false;
    }
}

*no-gc
public lock class Types {
    public class-manage tuple (Class<any>) {
        -arg elemTypes: Class<any>[];
        return classOf(none);
    }

    public class-manage bit (Class<any>) {
        -arg width: int;
        return classOf(int);
    }

    public class-manage sbit (Class<any>) {
        -arg width: int;
        return classOf(int);
    }

    public class-manage classesWithMark (Class<any>[]) {
        -arg markType: Class<any>;
        return [];
    }

    public class-manage forName (Class<any>?) {
        -arg name: string;
        return null;
    }
}
