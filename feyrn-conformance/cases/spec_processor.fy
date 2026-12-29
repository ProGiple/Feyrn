// test {"ref": "§7", "modes": ["check"], "error": "E2001.*lock"}
*applicate <- Application.VAR
public mark Freeze {
}
public mark-processor FreezeProcessor {
    compileExecute {
        -arg m: Freeze;
        -arg target: CompileTarget;
        if target as LockableCompileTarget lk {
            lk.setLock <- true;
        }
    }
}
class Probe {
    main {
        *freeze
        v: int = 4;
        v = 7;
    }
}
