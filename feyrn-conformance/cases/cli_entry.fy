// test {"ref": "FY-036", "out": "2\n", "modes": ["entry"], "probe": true}
class Probe {
    class-manage other {
        Console.log <- 2;
    }
    main {
        Console.log <- 1;
    }
}
