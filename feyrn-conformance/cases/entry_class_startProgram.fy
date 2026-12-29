// test {"ref": "FY-047", "out": "47\n", "modes": ["vm", "fbc"]}
class Start {
    startProgram {
        Console.log <- 47;
    }
}
class Probe {
    parent this public Start;
}
