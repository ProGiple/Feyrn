// test {"ref": "§38 Math", "out": "91\n"}
import feyrn.util.*;
class Probe {
    main {
        a: int = -91;
        Console.log <- Math.abs <- a;
    }
}
