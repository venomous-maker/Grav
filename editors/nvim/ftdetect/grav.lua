-- Filetype detection for Grav source files, and Apogee view templates
-- (users/show.tpl.html: HTML with apogee-view's syntax).
vim.filetype.add({
  extension = {
    grav = "grav",
  },
  pattern = {
    [".*%.tpl%.html"] = { "gravtemplate", { priority = 10 } },
  },
})
