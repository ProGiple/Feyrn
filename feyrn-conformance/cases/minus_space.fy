// test {"ref": "FY-002", "out": "-6\n"}
class Probe {
    main {
        arg: int = 6;
        n: int = - arg;
        Console.log <- n;
    }
}
