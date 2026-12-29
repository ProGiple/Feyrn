// test {"ref": "§26", "out": "xxxxxxxxxxxxxxxxxxxxxx\n23\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        a: string = "xxxxxxxxxxxxxxxxxxxxxx";
        b: string = a;
        a += "!";
        Console.log <- b;
        Console.log <- a.len;
    }
}
