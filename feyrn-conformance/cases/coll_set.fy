// test {"ref": "§38 Collections", "out": "1\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        s = new HashSet<int>;
        s.add <- 6;
        s.add <- 6;
        Console.log <- s.size;
    }
}
