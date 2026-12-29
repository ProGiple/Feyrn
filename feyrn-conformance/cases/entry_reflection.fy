// test {"ref": "FY-047", "out": "int\n", "modes": ["vm", "fbc"]}
contract Start {
    main {
        Console.log <- classOf(int).name;
    }
}
class Probe {
    contract this public Start;
}
