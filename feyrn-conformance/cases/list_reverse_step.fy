// test {"ref": "FY-024", "out": "42\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        items: ArrayList<int> = new ArrayList<int>;
        for i in 1..4 {
            items.add <- i;
        } sum: int = 0;
        for-reverse n in items step 2 {
            sum = sum * 10 + n;
        } Console.log <- sum;
    }
}
