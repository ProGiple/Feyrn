// test {"ref": "§38 Collections", "out": "5\n3\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        q = new ArrayDeque<int>;
        q.addFirst <- 3;
        q.addLast <- 5;
        Console.log <- q.pollLast ?? -1;
        Console.log <- q.poll ?? -1;
    }
}
