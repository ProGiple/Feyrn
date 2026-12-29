// test {"ref": "FY-047", "out": "49\n", "modes": ["vm", "fbc"]}
contract Start {
    main {
        Console.log <- 47;
    }
}
class Probe {
    contract this public Start;
    override main {
        Console.log <- 49;
    }
}
