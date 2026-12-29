// test {"ref": "FY-035", "out": "sample\n", "modes": ["vm", "fbc"], "args": ["sample"]}
class Probe {
    main {
        -arg args: string[];
        Console.log <- args[0];
    }
}
