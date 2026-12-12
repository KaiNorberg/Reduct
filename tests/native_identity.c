#include <reduct/reduct.h>

static reduct_handle_t reduct_test_first(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_UNUSED(reduct);
    REDUCT_UNUSED(argc);
    REDUCT_UNUSED(argv);

    return REDUCT_HANDLE_FROM_NUMBER(1);
}

static reduct_handle_t reduct_test_second(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_UNUSED(reduct);
    REDUCT_UNUSED(argc);
    REDUCT_UNUSED(argv);

    return REDUCT_HANDLE_FROM_NUMBER(2);
}

REDUCT_MODULE_EXPORT reduct_handle_t reduct_module_init(reduct_t* reduct)
{
    return REDUCT_HANDLE_CREATE_ALIST(reduct, 2, "first", REDUCT_HANDLE_CREATE_NATIVE(reduct, reduct_test_first), "second",
        REDUCT_HANDLE_CREATE_NATIVE(reduct, reduct_test_second));
}
