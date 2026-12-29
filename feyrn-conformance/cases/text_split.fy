// test {"ref": "§26", "out": "b\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        s: string = "a:b:c";
        xs = s.split <- ":";
        Console.log <- xs[1];
    }
}
