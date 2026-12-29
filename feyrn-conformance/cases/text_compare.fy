// test {"ref": "§26", "out": "true\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        a: string = "aa";
        b: string = "ab";
        Console.log <- a < b;
    }
}
