// test {"ref": "§26", "out": "zzzzzzzzzzzzzzzzzzzzzzzz\n25\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        a: string = "zzzzzzzzzzzzzzzzzzzzzzzz";
        b: string = a;
        a += "!";
        Console.log <- b;
        Console.log <- a.len;
    }
}
