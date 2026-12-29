// test {"ref": "§25", "out": "4\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        v: Shared<int> = new Shared<int> <- 4;
        Console.log <- v.get;
    }
}
