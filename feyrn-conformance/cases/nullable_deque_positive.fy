// test {"ref": "FY-043", "out": "7\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        q = new ArrayDeque<int>;
        q.addLast <- 7;
        Console.log <- q.poll ?? 42;
    }
}
