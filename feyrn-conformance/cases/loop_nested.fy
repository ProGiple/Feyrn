// test {"ref": "§5", "out": "1\n2\n3\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        for a in 1..3 {
            for b in 1..3 {
                Console.log <- b;
                loop^0.break;
            } after {
                Console.log <- 2;
            }
        } after {
            Console.log <- 3;
        }
    }
}
