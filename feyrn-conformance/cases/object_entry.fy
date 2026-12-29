// test {"ref": "FY-047", "out": "11\n", "modes": ["vm", "fbc"]}
contract Launch {
    main {
        Console.log <- 11;
    }
}
class Probe {
    contract this public Launch;
}
