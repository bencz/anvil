/* A layout pragma MCC does not implement must be refused, not ignored. */
#pragma scalar_storage_order big-endian
struct would_have_changed_layout {
    char tag;
    int value;
};

int main(void) { return 0; }
