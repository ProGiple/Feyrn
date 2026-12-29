// test {"ref": "§5", "out": "9\n", "modes": ["vm", "fbc"]}
class Probe {
    rhs (int) {
        Console.log <- "rhs";
        return 4;
    }
    main {
        v: int? = 9;
        Console.log <- v ?? rhs;
    }
}
