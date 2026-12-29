// test {"ref": "§9", "out": "true\n", "modes": ["vm", "fbc"]}
class Probe {
    trouble (int~) {
        ex: RuntimeException = new RuntimeException <- "oops";
        ex.throw;
        return 0;
    }
    main {
        a: int~ = trouble;
        Console.log <- a.hasException;
        a.suppress;
    }
}
