// test {"ref": "§1.2", "out": "123\n", "modes": ["vm", "fbc"]}
class Probe {
    calc (int) {
        -arg a: int;
        -arg b: int = 7;
        -arg c: int = 8;
        return a * 100 + b * 10 + c;
    }
    main {
        Console.log <- calc <- 1, c: 3, b: 2;
    }
}
