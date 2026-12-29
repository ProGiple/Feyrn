// test {"ref": "FY-020", "out": "main\ninit\n7\n", "modes": ["vm", "fbc"]}
class Probe {
    class-manage init (int) {
        Console.log <- "init";
        return 7;
    }
    val (int) {
        lazy class-manage n: int = Probe.init;
        return n;
    }
    main {
        Console.log <- "main";
        Console.log <- val;
    }
}
