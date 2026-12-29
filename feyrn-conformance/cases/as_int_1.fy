// test {"ref": "FY-044", "out": "true\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        x: int = 1;
        if x as int {
            Console.log <- true;
        } else {
            Console.log <- false;
        }
    }
}
