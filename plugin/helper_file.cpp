#include "inject.h"
#include "install.h"
extern const u8 HelperData[] =
{
#embed <talnx2_helper.nso>
};
extern const size_t HelperSize = sizeof(HelperData);
extern const u8 FlowHelperData[] =
{
#embed <talnx2.nxh>
};
extern const size_t FlowHelperSize = sizeof(FlowHelperData);
extern const u8 InjectData[] =
{
#embed <talnx2_inject.bin>
};
extern const size_t InjectSize = sizeof(InjectData);
