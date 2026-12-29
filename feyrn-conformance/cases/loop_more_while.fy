// test {"ref": "§5, 18", "out": "1\n3\n9\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        i: int = 0;
        while i < 5 do {
            i++;
            if i == 2 {
                proceed;
            } if i == 4 {
                break;
            } Console.log <- i;
        } after {
            Console.log <- 9;
        }
    }
}
