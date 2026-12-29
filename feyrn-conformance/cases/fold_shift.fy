// test {"ref": "§30", "out": "14\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        Console.log <- (7 << 3) >> 2;
    }
}
