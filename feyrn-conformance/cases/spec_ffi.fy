// test {"ref": "§24", "out": "27\n456\n", "modes": ["vm", "fbc"]}
class Probe {
    class-manage extern "C" abs (int) {
        -arg x: int;
    }
    class-manage extern "C" atoi (int) {
        -arg s: string;
    }
    main {
        Console.log <- (abs <- -27);
        Console.log <- (atoi <- "456");
    }
}
