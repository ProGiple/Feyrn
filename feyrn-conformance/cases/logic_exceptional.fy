// test {"ref": "§9", "out": "false\n16\n", "modes": ["vm", "fbc"]}
class Probe {
    twice (int~) {
        -arg n: int;
        return n * 2;
    }
    main {
        a: int~ = twice <- 8;
        Console.log <- a.hasException;
        v: int = a;
        Console.log <- v;
    }
}
