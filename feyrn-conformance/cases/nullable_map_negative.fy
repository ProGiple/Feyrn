// test {"ref": "FY-043", "out": "true\n-1\n-1\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        m = new HashMap<int, int>;
        m.put <- 5, -1;
        Console.log <- m.containsKey <- 5;
        x: int? = m.get <- 5;
        Console.log <- x ?? 42;
        Console.log <- m.getOrDefault <- 5, 42;
    }
}
