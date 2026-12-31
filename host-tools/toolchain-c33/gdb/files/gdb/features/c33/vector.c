/* THIS FILE IS GENERATED.  -*- buffer-read-only: t -*- vi:set ro:
  Original: vector.xml */

#include "gdbsupport/tdesc.h"

static int
create_feature_c33_vector (struct target_desc *result, long regnum)
{
  struct tdesc_feature *feature;

  feature = tdesc_create_feature (result, "org.gnu.gdb.c33.vector");
  tdesc_type *element_type;
  element_type = tdesc_named_type (feature, "uint8");
  tdesc_create_vector (feature, "v16u8", element_type, 16);

  element_type = tdesc_named_type (feature, "uint16");
  tdesc_create_vector (feature, "v8u16", element_type, 8);

  element_type = tdesc_named_type (feature, "uint32");
  tdesc_create_vector (feature, "v4u32", element_type, 4);

  element_type = tdesc_named_type (feature, "ieee_single");
  tdesc_create_vector (feature, "v4f32", element_type, 4);

  element_type = tdesc_named_type (feature, "ieee_double");
  tdesc_create_vector (feature, "v2f64", element_type, 2);

  tdesc_type_with_fields *type_with_fields;
  type_with_fields = tdesc_create_union (feature, "vec128");
  tdesc_type *field_type;
  field_type = tdesc_named_type (feature, "v16u8");
  tdesc_add_field (type_with_fields, "b", field_type);
  field_type = tdesc_named_type (feature, "v8u16");
  tdesc_add_field (type_with_fields, "h", field_type);
  field_type = tdesc_named_type (feature, "v4u32");
  tdesc_add_field (type_with_fields, "w", field_type);
  field_type = tdesc_named_type (feature, "v4f32");
  tdesc_add_field (type_with_fields, "s", field_type);
  field_type = tdesc_named_type (feature, "v2f64");
  tdesc_add_field (type_with_fields, "d", field_type);

  tdesc_create_reg (feature, "v0", regnum++, 1, NULL, 128, "vec128");
  tdesc_create_reg (feature, "v1", regnum++, 1, NULL, 128, "vec128");
  tdesc_create_reg (feature, "v2", regnum++, 1, NULL, 128, "vec128");
  tdesc_create_reg (feature, "v3", regnum++, 1, NULL, 128, "vec128");
  tdesc_create_reg (feature, "v4", regnum++, 1, NULL, 128, "vec128");
  tdesc_create_reg (feature, "v5", regnum++, 1, NULL, 128, "vec128");
  tdesc_create_reg (feature, "v6", regnum++, 1, NULL, 128, "vec128");
  tdesc_create_reg (feature, "v7", regnum++, 1, NULL, 128, "vec128");
  tdesc_create_reg (feature, "v8", regnum++, 1, NULL, 128, "vec128");
  tdesc_create_reg (feature, "v9", regnum++, 1, NULL, 128, "vec128");
  tdesc_create_reg (feature, "v10", regnum++, 1, NULL, 128, "vec128");
  tdesc_create_reg (feature, "v11", regnum++, 1, NULL, 128, "vec128");
  tdesc_create_reg (feature, "v12", regnum++, 1, NULL, 128, "vec128");
  tdesc_create_reg (feature, "v13", regnum++, 1, NULL, 128, "vec128");
  tdesc_create_reg (feature, "v14", regnum++, 1, NULL, 128, "vec128");
  tdesc_create_reg (feature, "v15", regnum++, 1, NULL, 128, "vec128");
  return regnum;
}
