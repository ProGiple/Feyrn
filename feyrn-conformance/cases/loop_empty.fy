// test {"ref": "§5", "out": "0\n99\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        for i in 3..1 {
            Console.log <- i;
        } else {
            Console.log <- 0;
        } after {
            Console.log <- 99;
        }
    }
}
