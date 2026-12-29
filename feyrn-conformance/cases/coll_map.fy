// test {"ref": "§38 Collections", "out": "49\n17\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        m = new HashMap<int, int>;
        for i in 1..50 {
            m.put <- i, i * 2;
        } m.remove <- 9;
        m.put <- 12, 17;
        Console.log <- m.size;
        Console.log <- m.getOrDefault <- 12, -1;
    }
}
