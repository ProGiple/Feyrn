// test {"ref": "FY-039", "out": "2147483647\n", "probe": false}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Bits.mask <- 31;
    }
}
