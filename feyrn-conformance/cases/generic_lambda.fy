// test {"ref": "§14", "out": "18\n", "modes": ["vm", "fbc"]}
lambda-contract Mapper {
    embody apply (int) {
        -arg item: int;
    }
}
class Probe {
    calc (int) {
        -arg v: int;
        -arg fn: Mapper;
        return fn.apply <- v;
    }
    main {
        Console.log <- calc <- 6, [v] => v * 3;
    }
}
