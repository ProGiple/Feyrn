// test {"ref": "§1.3", "out": "rhs\ntrue\n", "modes": ["vm", "fbc"]}
class Probe {
    trace (bool) {
        Console.log <- "rhs";
        return true;
    }
    main {
        Console.log <- false || trace;
    }
}
