// test {"ref": "§5", "out": "1\n99\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        for i in 1..5 {
            Console.log <- i;
            break;
        } else {
            Console.log <- 0;
        } after {
            Console.log <- 99;
        }
    }
}
