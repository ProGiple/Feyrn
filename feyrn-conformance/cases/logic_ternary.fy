// test {"ref": "§5", "out": "L\n7\n", "modes": ["vm", "fbc"]}
class Probe {
    left (int) {
        Console.log <- "L";
        return 7;
    }
    right (int) {
        Console.log <- "R";
        return 8;
    }
    main {
        flag: bool = true;
        n: int = flag ? left : right;
        Console.log <- n;
    }
}
