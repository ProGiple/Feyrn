// test {"ref": "§26", "out": "bcd\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        s: string = "abcde";
        Console.log <- s.substring <- 1, 4;
    }
}
