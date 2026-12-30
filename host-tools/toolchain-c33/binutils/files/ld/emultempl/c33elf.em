# This shell script emits a C file. -*- C -*-
#   Copyright (C) 2026 Free Software Foundation, Inc.
#
# This file is part of the GNU Binutils.
#
# This program is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program; if not, write to the Free Software
# Foundation, Inc., 51 Franklin Street - Fifth Floor, Boston,
# MA 02110-1301, USA.
#

# Sourced from elf.em for the C33 Linux and FDPIC emulations: the
# long-branch stubs of short calls out of range (bfd/elf32-c33.c).
# After metagelf.em and hppaelf.em.
#
fragment <<EOF

#include "ldctor.h"
#include "elf32-c33.h"

/* The fake input file that holds the stub sections.  */
static lang_input_statement_type *stub_file;

/* Whether the sections were laid out again (-1) or are to be (1).  */
static int need_laying_out = 0;

/* The largest group of input sections one stub section serves; 1 selects
   the default.  */
static bfd_signed_vma group_size = 1;

/* Before the input files are opened, make the stubs' input file.  */

static void
c33elf_create_output_section_statements (void)
{
  /* ld -r makes no stubs, and a file without flags cannot be merged.  */
  if (!elf32_c33_stubs_p (link_info.output_bfd)
      || bfd_link_relocatable (&link_info))
    return;

  stub_file = lang_add_input_file ("linker stubs",
				   lang_input_file_is_fake_enum,
				   NULL);
  stub_file->the_bfd = bfd_create ("linker stubs", link_info.output_bfd);
  if (stub_file->the_bfd == NULL
      || ! bfd_set_arch_mach (stub_file->the_bfd,
			      bfd_get_arch (link_info.output_bfd),
			      bfd_get_mach (link_info.output_bfd)))
    {
      fatal (_("%P: can not create BFD: %E\n"));
      return;
    }

  stub_file->the_bfd->flags |= BFD_LINKER_CREATED;
  ldlang_add_file (stub_file);
}

struct hook_stub_info
{
  lang_statement_list_type add;
  asection *input_section;
};

/* Insert the stub section before the input section it precedes, in the
   statements.  */

static bool
hook_in_stub (struct hook_stub_info *info, lang_statement_union_type **lp)
{
  lang_statement_union_type *l;
  bool ret;

  for (; (l = *lp) != NULL; lp = &l->header.next)
    {
      switch (l->header.type)
	{
	case lang_constructors_statement_enum:
	  ret = hook_in_stub (info, &constructor_list.head);
	  if (ret)
	    return ret;
	  break;

	case lang_output_section_statement_enum:
	  ret = hook_in_stub (info,
			      &l->output_section_statement.children.head);
	  if (ret)
	    return ret;
	  break;

	case lang_wild_statement_enum:
	  ret = hook_in_stub (info, &l->wild_statement.children.head);
	  if (ret)
	    return ret;
	  break;

	case lang_group_statement_enum:
	  ret = hook_in_stub (info, &l->group_statement.children.head);
	  if (ret)
	    return ret;
	  break;

	case lang_input_section_enum:
	  if (l->input_section.section == info->input_section)
	    {
	      *lp = info->add.head;
	      *(info->add.tail) = l;
	      return true;
	    }
	  break;

	case lang_data_statement_enum:
	case lang_reloc_statement_enum:
	case lang_object_symbols_statement_enum:
	case lang_output_statement_enum:
	case lang_target_statement_enum:
	case lang_input_statement_enum:
	case lang_assignment_statement_enum:
	case lang_padding_statement_enum:
	case lang_address_statement_enum:
	case lang_fill_statement_enum:
	  break;

	default:
	  FAIL ();
	  break;
	}
    }
  return false;
}

/* For elf32_c33_size_stubs: a new stub section, linked just before
   INPUT_SECTION.  */

static asection *
c33elf_add_stub_section (const char *stub_sec_name, asection *input_section)
{
  asection *stub_sec;
  flagword flags;
  lang_output_section_statement_type *os;
  struct hook_stub_info info;

  flags = (SEC_ALLOC | SEC_LOAD | SEC_READONLY | SEC_CODE
	   | SEC_HAS_CONTENTS | SEC_IN_MEMORY | SEC_KEEP);
  stub_sec = bfd_make_section_anyway_with_flags (stub_file->the_bfd,
						 stub_sec_name, flags);
  if (stub_sec == NULL)
    goto err_ret;
  bfd_set_section_alignment (stub_sec, 1);

  os = lang_output_section_get (input_section->output_section);
  info.input_section = input_section;
  lang_list_init (&info.add);
  lang_add_section (&info.add, stub_sec, NULL, NULL, os);
  if (info.add.head == NULL)
    goto err_ret;
  if (hook_in_stub (&info, &os->children.head))
    return stub_sec;

 err_ret:
  einfo (_("%X%P: can not make stub section: %E\n"));
  return NULL;
}

/* For elf32_c33_size_stubs: lay the sections out again after the stub
   sections grew.  */

static void
c33elf_layout_sections_again (void)
{
  ldelf_map_segments (true);
  need_laying_out = -1;
}

static void
build_section_lists (lang_statement_union_type *statement)
{
  if (statement->header.type == lang_input_section_enum)
    {
      asection *i = statement->input_section.section;

      if (i->sec_info_type != SEC_INFO_TYPE_JUST_SYMS
	  && (i->flags & SEC_EXCLUDE) == 0
	  && i->output_section != NULL
	  && i->output_section->owner == link_info.output_bfd)
	elf32_c33_next_input_section (&link_info, i);
    }
}

/* Size and build the stubs once the sections are allocated.  */

static void
gld${EMULATION_NAME}_after_allocation (void)
{
  int ret;

  /* .eh_frame and .stab edits leave code sizes alone, so stubs are sized
     after them.  */
  ret = bfd_elf_discard_info (&link_info);
  if (ret < 0)
    {
      einfo (_("%X%P: .eh_frame/.stab edit: %E\n"));
      return;
    }
  else if (ret > 0)
    need_laying_out = 1;

  if (stub_file != NULL && !bfd_link_relocatable (&link_info))
    {
      ret = elf32_c33_setup_section_lists (link_info.output_bfd, &link_info);
      if (ret < 0)
	{
	  einfo (_("%X%P: can not size stub section: %E\n"));
	  return;
	}
      lang_for_each_statement (build_section_lists);
      if (!elf32_c33_size_stubs (link_info.output_bfd, stub_file->the_bfd,
				 &link_info, group_size,
				 &c33elf_add_stub_section,
				 &c33elf_layout_sections_again))
	{
	  einfo (_("%X%P: can not size stub section: %E\n"));
	  return;
	}
    }

  if (need_laying_out != -1)
    ldelf_map_segments (need_laying_out);

  if (stub_file != NULL
      && !bfd_link_relocatable (&link_info)
      && stub_file->the_bfd->sections != NULL
      && !elf32_c33_build_stubs (&link_info))
    einfo (_("%X%P: can not build stubs: %E\n"));
}

EOF

PARSE_AND_LIST_LONGOPTS='
  { "stub-group-size", required_argument, NULL, OPTION_STUBGROUP_SIZE },
'

PARSE_AND_LIST_OPTIONS='
  fprintf (file, _("\
  --stub-group-size=N         Maximum size of a group of input sections that\n\
                                one stub section serves; 1 selects the\n\
                                default.\n"
		   ));
'

PARSE_AND_LIST_ARGS_CASES='
    case OPTION_STUBGROUP_SIZE:
      {
	const char *end;
	group_size = bfd_scan_vma (optarg, &end, 0);
	if (*end)
	  fatal (_("%P: invalid number `%s'\''\n"), optarg);
      }
      break;
'

LDEMUL_AFTER_ALLOCATION=gld${EMULATION_NAME}_after_allocation
LDEMUL_CREATE_OUTPUT_SECTION_STATEMENTS=c33elf_create_output_section_statements
