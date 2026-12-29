// test {"ref": "§5", "out": "before\ninit\n7\n7\n", "modes": ["vm", "fbc"]}
class Probe {
    value (int) {
        Console.log <- "init";
        return 7;
    }
    main {
        lazy n = value;
        Console.log <- "before";
        Console.log <- n.invoke;
        Console.log <- n.invoke;
    }
}
