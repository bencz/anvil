#include <stdint.h>

int32_t kfp_count;
int64_t kfp_sum;
double kfp_acc;
float kfp_facc;
static const double kfp_table[8] = { 0.5, 1.25, -2.0, 3.0, 0.125, -0.75, 100.0, 1.03125 };

double kfpconst(int32_t item)
{
    double x = item, y = x * 1.5 + kfp_table[item & 7];
    y = y > 100.0 ? y - 100.0 : y;
    kfp_acc += y * 0.25;
    kfp_facc += (float)x * 0.0078125f;
    kfp_count += y < 0.0;
    kfp_sum += item;
    return y * 0.25 + 1000.5;
}
