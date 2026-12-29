// test {"ref": "§38 Collections", "out": "9\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        arr: int[] = [2,3,4];
        Arrays.fillInt <- arr, 9;
        Console.log <- arr[1];
    }
}
