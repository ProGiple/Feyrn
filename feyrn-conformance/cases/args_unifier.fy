// test {"ref": "§8", "out": "5\n6\n", "modes": ["vm", "fbc"]}
class Probe {
    calc^"plus" (int) {
        -arg x: int;
        return x + 2;
    }
    calc^"times" (int) {
        -arg x: int;
        return x * 2;
    }
    main {
        Console.log <- calc^"plus" <- 3;
        Console.log <- calc^"times" <- 3;
    }
}
