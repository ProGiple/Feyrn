// test {"ref": "§38 Math", "out": "9\n"}
import feyrn.util.*;
class Probe {
    main {
        a: int = 81;
        Console.log <- Math.sqrt <- a;
    }
}
