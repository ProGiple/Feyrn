// test {"ref": "§29 Bits", "out": "-FF\n"}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Bits.toBase <- -255, 16;
    }
}
