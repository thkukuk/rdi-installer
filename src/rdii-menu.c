// SPDX-License-Identifier: GPL-2.0-or-later

#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>
#include <locale.h>
#include <wchar.h>
#include <inttypes.h>

#include "basics.h"
#include "exec_cmd.h"
#include "nc-dialogs.h"
#include "rdii-menu.h"
#include "logger.h"
#include "zap_partition_table.h"

void
keywait(int y, int x, const char *text, int sec)
{
  const char spinner[] = "|/-\\";
  int spinner_idx = 0;
  int elapsed_ms = 0;
  const char *msg = "Press any key...";

  MSG_FUNC("y=%i, x=%i, text='%s', sec=%i", y, x, strempty(text), sec);

  if (text)
    msg = text;

  if (sec < 0)
    sec = 5;

  // Discard any keys pressed before we started waiting
  flushinp();

  // Set 100ms timeout for getch() to allow animation
  timeout(100);

  while (elapsed_ms < (sec*1000) || sec == 0)
    {
      if (sec)
	{
	  mvprintw(y, x, "%s %c", msg, spinner[spinner_idx]);
	  spinner_idx = (spinner_idx + 1) % 4;
	}
      else
	mvprintw(y, x, "%s", msg);
      refresh();
      int ch = getch();
      if (ch == KEY_RESIZE)
	{
	  // Terminal was resized, not an actual key press: redraw
	  // and keep waiting instead of treating this as "pressed".
	  MSG_INFO("keywait: terminal resized, ignoring");
	  continue;
	}
      if (ch != ERR)
	{
	  MSG_INFO("keywait: key pressed (code=%d)", ch);
	  break;
	}
      elapsed_ms += 100;
    }

  // Reset timeout back to blocking mode for the main menu
  timeout(-1);
}

static void
show_splash_screen(const char *name)
{
  int width = strlen(name) + 12;
  int height = 7;
  int start_x = (COLS - width) / 2;
  int start_y = (LINES - height) / 2 - 2;

  MSG_FUNC();

  clear();
  refresh();

  WINDOW *win = newwin(height, width, start_y, start_x);
  wbkgd(win, COLOR_PAIR(CP_SPLASH_BOX));

  /* The linux console (TERM=linux) does not support the wide-character
     interface used by wborder_set, so fall back to ACS single-line border. */
  const char *term = getenv("TERM");
  if (term && strcmp(term, "linux") == 0)
    {
      box(win, 0, 0);
    }
  else
    {
      cchar_t ls, rs, ts, bs, tl, tr, bl, br;

      setcchar(&ls, L"║", WA_NORMAL, 0, NULL);
      setcchar(&rs, L"║", WA_NORMAL, 0, NULL);
      setcchar(&ts, L"═", WA_NORMAL, 0, NULL);
      setcchar(&bs, L"═", WA_NORMAL, 0, NULL);
      setcchar(&tl, L"╔", WA_NORMAL, 0, NULL);
      setcchar(&tr, L"╗", WA_NORMAL, 0, NULL);
      setcchar(&bl, L"╚", WA_NORMAL, 0, NULL);
      setcchar(&br, L"╝", WA_NORMAL, 0, NULL);

      wborder_set(win, &ls, &rs, &ts, &bs, &tl, &tr, &bl, &br);
    }

  int text_y = height / 2;
  int text_x = (width - strlen(name)) / 2;
  mvwprintw(win, text_y, text_x, "%s", name);
  wrefresh(win);

  keywait(start_y+height, start_x, NULL, -1);

  delwin(win);
}

static char*
truncate_middle(const char *str, size_t max_len)
{
  size_t len = strlen(str);

  if (len <= max_len)
    return strdup(str); // Yes, we ignore OOM...

  char *result = malloc(max_len + 1);
  if (result == NULL)
    return NULL;

  // If max_len is too small to even fit the "...", fallback to a hard truncation at the end
  if (max_len < 3)
    {
      strncpy(result, str, max_len);
      result[max_len] = '\0';
      return result;
    }

  // Calculate how many characters from the original string we can keep
  size_t keep_len = max_len - 3;
  size_t prefix_len = keep_len / 2;
  size_t suffix_len = keep_len - prefix_len;

  // Construct the new string: [prefix] + "..." + [suffix]
  strncpy(result, str, prefix_len);
  char *cp = stpcpy(result + prefix_len, "...");
  stpcpy(cp, str + (len - suffix_len));

  return result;
}


int
show_post_menu(void)
{
  const char *options[] = {
    "Reboot",
    "Try Again/Next Image",
    "PowerOff",
    "Exit"
  };
  int num_options = sizeof(options) / sizeof(options[0]);
  int selected = 0;
  int r;

  MSG_FUNC();

  while (1)
    {
      selected = choose_entry(4, options, num_options, selected, NULL, NULL);
      switch(selected)
	{
	case 0: // Reboot
	  MSG_INFO("Calling exec_cmd(reboot)");
	  r = exec_cmd(true, "reboot", "reboot", NULL);
	  if (r != 0)
	    keywait(LINES-3, 0, NULL, 0);
	  return r;
	case 1: // Try Again/Next Image
	  MSG_INFO("Try Again/Next Image selected");
	  return 1;
	case 2: // PowerOff
	  MSG_INFO("Calling exec_cmd(poweroff)");
	  r = exec_cmd(true, "poweroff", "poweroff", NULL);
	  if (r != 0)
	    keywait(LINES-3, 0, NULL, 0);
	  return r;
	case 3: // Exit
	  MSG_INFO("Quit");
	  return 0;
	default:
	  MSG_WARN("Menu returned with %i", selected);
	  return -EIO;
	}
    }
}

static const char *main_menu_help_text =
  "RDI-installer is a raw disk image installer, whose main "
  "purpose is to have a comfortable and robust tool to boot on bare metal "
  "and install a raw disk image on that hardware.\n\n"

  "Hardware Requirements\n"
  "---------------------\n"
  "Currently, only x86-64 systems with UEFI firmware and a minimum of 2GB of memory are supported.\n\n"
  "Compressed Raw Images\n"
  "---------------------\n"
  "Raw Images compressed with xz, gzip, bzip2, or zstd are supported. The images will be decompressed on the fly while writing to disk.\n\n"
  "Raw Image Verification\n"
  "----------------------\n"
  "The rdi-installer application tries to download a GPG-signed sha256 hash for an image and uses that to verify the image.\n\n"
  "If the image URL is:\n"
  "   https://download.example.org/example-image.raw.xz\n\n"
  "Attempts will be made to also download:\n"
  "   https://download.example.org/example-image.raw.xz.sha256\n"
  "   https://download.example.org/example-image.raw.xz.sha256.asc\n\n"
  "Signature verification is performed by gpgv using the keyrings /usr/lib/systemd/import-pubring.pgp and /etc/systemd/import-pubring.pgp "
  "(whichever of the two exist). The signing key must be imported into one of these keyrings for verification to succeed. If the signature "
  "file cannot be downloaded or verification fails, the installer will warn the user but still allow the installation to proceed.\n\n"
  "Options\n"
  "-------\n"
  "Options can be provided either via the kernel cmdline during boot or through a configuration file.\n\n"
  "Parameters:\n\n"
  "* rdii.url\n"
  "  - Format: HTTP URL or local file path\n"
  "  - Description: Specifies the URL or filename from which the image to be installed can be downloaded.\n\n"
  "* rdii.device\n"
  "  - Format: /dev/...\n"
  "  - Description: The target device on which the image should be installed.\n\n"
  "* rdii.mdraid\n"
  "  - Format: /dev/...\n"
  "  - Description: Second device to pair with rdii.device for an MD Raid 1 setup.\n\n"
  "* rdii.keymap\n"
  " - Format: Keymap name\n"
  " - Description: Configures the keyboard key mapping table. This is only applied when running on a Linux virtual console\n"
  "   (ignored on serial consoles and pseudo terminals).\n\n"
  "* rdii.preserve-ssh-hostkey\n"
  " - Format: true / false / yes / no / 1 / 0\n"
  " - Description: Preserves SSH host keys from the existing installation and restores them to the new installation.\n\n"
  "* rdii.download_server\n"
  " - Format: HTTP URL\n"
  " - Description: Base URL from which a list of raw disk images can be retrieved for selection.\n\n"
  "* rdii.minsize\n"
  " - Format: Number of bytes, or a number followed by KB, MB, GB, or TB\n"
  " - Description: Minimum disk size for a device to be offered as installation target. Default: 10GB.\n\n"
  "* rdii.pubkey\n"
  " - Format: http(s)/ftp URL or Base64 Encoded\n"
  " - Description: Imports an additional gpg public key into /etc/systemd/import-pubring.pgp, used alongside the vendor keyring at "
  "/usr/lib/systemd/import-pubring.pgp to verify downloaded images signed "
  "with a key other than the official one. If the value is a URL, the key is downloaded from it; otherwise it is treated as a "
  "Base64 encoded key and decoded directly. Can be specified more than once.\n\n"
  "Note: Additional images can be specified using rdii.url1 and rdii.url2. When rdi-installer starts, the user will be prompted"
  " to select which image to install.\n\n"
  "SSH Host Key Preservation\n"
  "-------------------------\n"
  "The rdii.preserve-ssh-hostkey option enables automatic preservation of SSH host keys during installation. When enabled, the installer "
  "performs the following:\n\n"
  "1. Before writing the new image, it scans all partitions on the target device using supported filesystems (ext2, ext3, ext4, xfs, btrfs) "
  "for /etc/ssh/ssh_host_* files.\n"
  "2. It backs up any discovered SSH host keys to a temporary directory.\n"
  "3. After writing and mounting the new image, it restores the backed-up keys to the new installation's /etc/ssh/ directory (only if no "
  "host keys already exist in the new installation).\n\n"
  "This feature prevents SSH \"host key changed\" warnings on client systems connecting to the reinstalled machine.\n\n"
  "MD Raid (Raid 1)\n"
  "----------------\n"
  "During installation a MD Raid can be created and used as device for the image. If rdii.mdraid is set, rdii.device is the first "
  "device of the MD Raid and rdii.mdraid is the second device. rdi-installer does not make any modifications to the image, it needs "
  " to contain already everything to assembly the MD device during boot.\n\n"
  "Configuration File\n"
  "------------------\n"
  "The rdii-config configuration file is used by rdi-installer to "
  "provision installation sources, targets, network interfaces, proxies, and remote SSH access.\n\n"
  "Syntax rules:\n"
  "- Define one key=value parameter per line.\n"
  "- Empty lines are ignored.\n"
  "- Text following the comment character (#) is ignored.\n\n"
  "File locations:\n"
  "- If a configuration file is not specified on the command line, tools search for /run/rdi-installer/rdii-config.\n"
  "- During boot, rdii-fetch-config checks the installer's boot source location to fetch a configuration file, saving it to /run/rdi-installer/rdii-config.\n"
  "- The fetching process replaces the .efi extension with .rdii-config.\n"
  "  Examples:\n"
  "  * Booting via UEFI HTTP from http://192.168.122.1/rdi-installer.x86-64.efi causes rdii-fetch-config to \n"
  "    look for http://192.168.122.1/rdi-installer.x86-64.rdii-config.\n"
  "  * Booting a UKI image from <ESP>/EFI/Linux/rdi-installer.efi causes rdii-fetch-config to look for <ESP>/EFI/Linux/rdi-installer.rdii-config.\n"
  "- If the kernel command line (/proc/cmdline) contains rdii.config=<url>, rdii-fetch-config downloads the configuration from that URL instead, taking precedence over the boot source location.\n\n"
  "Example configuration file content:\n\n"
  "  rdii.device=/dev/vda\n"
  "  rdii.url=https://download.opensuse.org/tumbleweed/appliances/Tumbleweed-OEM.x86_64-KDE.raw.xz\n"
  "  rdii.url1=https://download.opensuse.org/tumbleweed/appliances/openSUSE-MicroOS.x86_64-SelfInstall.raw.xz\n"
  "  rdii.keymap=de-nodeadkeys\n"
  "  rdii.preserve-ssh-hostkey=true\n"
  "  ssh=1\n"
  "  ssh.key=ZXhhbXBsZSBzc2ggcHVibGljIGtleQo=\n\n\n"
  "Explore the rdi-installer GitHub page (https://github.com/thkukuk/rdi-installer) for detailed information, available parameters, and supplementary tools.\n";

static int
show_main_menu(const char *def_image, const char *def_device, const char *def_mdraid,
		const char *def_keymap, bool preserve_ssh_hostkey, uint64_t minsize)
{
  _cleanup_free_ char *image_entry = NULL;
  _cleanup_free_ char *target_entry = NULL;
  _cleanup_free_ char *mdraid_entry = NULL;
  _cleanup_free_ char *image = NULL;
  _cleanup_free_ char *device = NULL; // standard device or first device of mdraid
  _cleanup_free_ char *mdraid = NULL; // second device for mdraid
  _cleanup_free_ char *keymap = NULL;
  const char *options[] = {
    "Select Image",
    "Select Target",
    "Enable MD Raid1",
    "Settings",
    "System Information",
    "Start Installation",
    "Destroy Partition Table",
    "Refresh Screen",
    "Abort",
    "Reboot System",
    "PowerOff"
  };
  int num_options = sizeof(options) / sizeof(options[0]);
  int selected = 0;
  int r;

  if (def_image)
    {
      image = strdup(def_image);
      if (!image)
	return -ENOMEM;
    }
  if (def_device)
    {
      device = strdup(def_device);
      if (!device)
	return -ENOMEM;
    }
  if (def_mdraid)
    {
      mdraid = strdup(def_mdraid);
      if (!mdraid)
	return -ENOMEM;
    }
  if (def_keymap)
    {
      keymap = strdup(def_keymap);
      if (!keymap)
	return -ENOMEM;
    }

  // Adjust menu entries
  if (!isempty(image))
    {
      _cleanup_free_ char *cp = truncate_middle(image, COLS-22);

      if (asprintf(&image_entry, "%s (%s)", options[0], cp) < 0)
	return -ENOMEM;
      options[0] = image_entry;
    }
  if (!isempty(device))
    {
      if (asprintf(&target_entry, "%s (%s)", options[1], device) < 0)
	return -ENOMEM;
      options[1] = target_entry;
    }

  if (!isempty(image) && !isempty(device))
    selected = 5;

  while (1)
    {
      selected = choose_entry(4, options, num_options,
                              selected, "Raw Disk Installer", main_menu_help_text);
      switch(selected)
	{
	case 0: // Select Image
	  {
	    select_installation_source(image, &image);
	    if (!isempty(image))
	      {
		_cleanup_free_ char *cp = truncate_middle(image, COLS-22);

		image_entry = mfree(image_entry);
		if (asprintf(&image_entry, "Select Image (%s)", cp) < 0)
		  return -ENOMEM;
		options[selected] = image_entry;
		// if we need a device pre-select that, else pre-select installation
		if (isempty(device))
		  selected = 1;
		else
		  selected = 5;
	      }
	  }
	  break;
	case 1: // Select Target
	  {
            const char *help_text_select = "Select the device on which the image should be installed.";
	    select_target_device(minsize, &device, help_text_select);
	    if (!isempty(device))
	      {
		target_entry = mfree(target_entry);
		if (asprintf(&target_entry, "Select Target (%s)", device) < 0)
		  return -ENOMEM;
		options[selected] = target_entry;
		// if we have an image, too, pre-select installation, else pre-select image
		if (isempty(image))
		  selected = 0;
		else
		  selected = 5;
	      }
	  }
	  break;
	case 2: // Enable mdraid
	  {
	    if (select_mdraid_devices(minsize, &device, &mdraid) == 0)
	      {
		if (!isempty(device) && !isempty(mdraid))
		  {
		    mdraid_entry = mfree(mdraid_entry);
		    if (asprintf(&mdraid_entry, "Enable MD Raid1 (%s, %s)",
				 device, mdraid) < 0)
		      return -ENOMEM;
		    options[selected] = mdraid_entry;
		  }
	      }
	  }
	  break;
	case 3: // Settings
	  settings(&keymap, &preserve_ssh_hostkey);
	  break;
	case 4: // System Information
	  show_sysinfo();
	  break;
	case 5: // Start Installation
	  if (isempty(image) || isempty(device))
	    show_error_popup("Installation image and target device are required!",
			     NULL, NULL);
	  else
	    {
	      r = run_installation(image, device, mdraid, preserve_ssh_hostkey, false);
	      if (r == 0)
		{
		  r = show_post_menu();
		  if (r == 0)
		    return 0;
		}
	    }
	  break;
	case 6: // Destroy partition table
          const char *help_text_destroy = "Select the device which has to be destroyed.\n"
            "Proceeding will wipe the MBR, Primary GPT, and Backup GPT partition tables from the selected block device.";

	  select_target_device(0, &device, help_text_destroy);
	  if (!isempty(device))
	    {
	      _cleanup_free_ char *errmsg = NULL;

	      if (!show_warning_popup("WARNING: PERMANENT DATA LOSS - Are you absolutely sure?",
				      device, NULL))
		break;

	      if (zap_partition_tables(device, &errmsg) < 0)
		{
		  MSG_ERROR("ERROR: Destroying partition table failed: %s", errmsg);
		  show_error_popup("ERROR: Destroying partition table failed!",
				   errmsg, NULL);
		}
	      else
		{
		  MSG_INFO("Destroying partition table on device '%s' successful.", device);
		  print_global_header_footer(NULL, SELECTION); // remove warning popup
		  refresh();
		  show_info_popup("Destroying partition table was successful", NULL);
		}
	    }
	  break;
	case 7: // Refresh Screen
	  // loop will redraw screen
	  break;
	case 8: // Abort
	  return 0;
	  break;
	case 9: // Reboot
	  r = exec_cmd(true, "reboot", "reboot", NULL);
	  if (r != 0)
	    keywait(LINES-3, 0, NULL, 0);
	  return r;
	case 10: // PowerOff
	  r = exec_cmd(true, "poweroff", "poweroff", NULL);
	  if (r != 0)
	    keywait(LINES-3, 0, NULL, 0);
	  return r;
	case -ECANCELED:
	  return 0;
	  break;
	default:
          show_error_popup("Internal Error", NULL, NULL);
	  abort();
	  break;
	}
    }

  return 0;
}

static int
select_image(const char *image1, const char *image2,
	     const char *image3)
{
  _cleanup_free_ char **options = NULL;

  MSG_FUNC("image1='%s', image2='%s', image3='%s'",
	   strempty(image1), strempty(image2), strempty(image3));

  options = calloc(3, sizeof(char *));
  if (!options)
    return -ENOMEM;

  options[0] = truncate_middle(strna(image1), COLS-8);
  options[1] = truncate_middle(strna(image2), COLS-8);
  options[2] = truncate_middle(strna(image3), COLS-8);

  return choose_entry(4, (const char **)options, 3, 0,
                      "Select Installation Source", NULL);
}

int
rdii_menu(const char *title, const char *image0, const char *image1,
	  const char *image2, const char *device, const char *mdraid,
	  const char *keymap, bool preserve_ssh_hostkey, uint64_t minsize)
{
  const char *image = NULL;
  int r;

  MSG_FUNC("image0='%s', image1='%s', image2='%s', device='%s', mdraid='%s', keymap='%s', preserve_ssh_hostkey=%i, minsize=%" PRIu64,
	   strempty(image0), strempty(image1), strempty(image2),
	   strempty(device), strempty(mdraid), strempty(keymap),
	   preserve_ssh_hostkey, minsize);

  show_splash_screen(title);

  if (!isempty(image0) && (!isempty(image1) || !isempty(image2)))
    {
      r = select_image(image0, image1, image2);
      switch(r)
        {
        case 0:
          image = image0;
          break;
        case 1:
          image = image1;
          break;
        case 2:
          image = image2;
          break;
        case -ECANCELED:
          endwin();
          return 0;
	default:
          MSG_ERROR("select_image() failed: %s", strerror(-r));
          show_error_popup("Internal Error", NULL, NULL);
          endwin();
          return r;
        }
    }
  else
    image = image0;

  r = show_main_menu(image, device, mdraid, keymap, preserve_ssh_hostkey, minsize);
  endwin();

  return r;
}
