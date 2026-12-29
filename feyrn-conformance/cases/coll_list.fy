// test {"ref": "§38 Collections", "out": "2\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        xs = new ArrayList<int>;
        xs.add <- 3;
        xs.add <- 5;
        xs.add <- 3;
        Console.log <- xs.lastIndexOf <- 3;
    }
}
