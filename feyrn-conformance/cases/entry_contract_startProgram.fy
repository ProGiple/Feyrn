// test {"ref": "FY-047", "out": "47\n", "modes": ["vm", "fbc"]}
contract Start {
    startProgram {
        Console.log <- 47;
    }
}
class Probe {
    contract this public Start;
}
