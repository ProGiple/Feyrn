// test {"ref": "§26", "out": "1F7\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        s: string = "F";
        s += 7;
        Console.log <- 1 + s;
    }
}
