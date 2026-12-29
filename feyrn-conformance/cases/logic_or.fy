// test {"ref": "§1.3", "out": "true\n", "modes": ["vm", "fbc"]}
class Probe {
    trace (bool) {
        Console.log <- "rhs";
        return true;
    }
    main {
        Console.log <- true || trace;
    }
}
