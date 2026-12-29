// test {"ref": "§26", "out": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n74\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        a: string = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
        b: string = a;
        a += "!";
        Console.log <- b;
        Console.log <- a.len;
    }
}
