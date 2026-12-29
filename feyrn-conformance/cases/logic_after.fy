// test {"ref": "§5", "out": "after\n42\n", "modes": ["vm", "fbc"]}
class Probe {
    run (int) {
        for x in 1..3 {
            return 42;
        } after {
            Console.log <- "after";
        } return 0;
    }
    main {
        Console.log <- run;
    }
}
