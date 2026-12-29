// test {"ref": "§26", "out": "na-na\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        s: string = "la-la";
        Console.log <- s.replace <- "la", "na";
    }
}
