// test {"ref": "§38 Collections", "out": "z\n2\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        m = new TreeMap<int, string>;
        m.put <- 5, "x";
        m.put <- 1, "y";
        m.put <- 5, "z";
        Console.log <- m.getOrDefault <- 5, "none";
        Console.log <- m.size;
    }
}
