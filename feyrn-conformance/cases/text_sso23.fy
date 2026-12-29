// test {"ref": "§26", "out": "yyyyyyyyyyyyyyyyyyyyyyy\n24\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        a: string = "yyyyyyyyyyyyyyyyyyyyyyy";
        b: string = a;
        a += "!";
        Console.log <- b;
        Console.log <- a.len;
    }
}
