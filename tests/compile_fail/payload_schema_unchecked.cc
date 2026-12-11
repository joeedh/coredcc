// A PayloadSchema can't be made around a record type without the check in `of`: a schema
// of an invalid type would be saved into a file that no build loads (A5 stage F1 review).
#include "coredcc/lib/payload_schema.h"

using namespace coredcc;

int main()
{
#ifdef COREDCC_COMPILE_FAIL
  SchemaPtr s = std::make_shared<const PayloadSchema>(litestl::io::RecordType());
#else
  SchemaPtr s = PayloadSchema::of(litestl::io::RecordType());
#endif
  return s ? 1 : 0;
}
