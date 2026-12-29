// test {"ref": "§26", "out": "v=21!\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        n: int = 3;
        Console.log <- "v=$[n * 7]!";
    }
}
