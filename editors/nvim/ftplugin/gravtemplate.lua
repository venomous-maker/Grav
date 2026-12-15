-- Apogee view templates (*.tpl.html). HTML's own settings first (indent,
-- matchit pairs), then the template's comments, and the Grav language server,
-- which reports the errors apogee-view would stop at, outlines the template and
-- goes to the views it names (@extends, @include, <x-alert>) with gd.
vim.cmd("runtime! ftplugin/html.vim ftplugin/html_*.vim ftplugin/html/*.vim")
vim.bo.commentstring = "{{-- %s --}}"
vim.bo.comments = "s:{{--,e:--}}"
if vim.b.match_words then
  vim.b.match_words = vim.b.match_words
    .. ",@\\%(if\\|unless\\|isset\\)\\>:@\\%(elseif\\|else\\)\\>:@end\\%(if\\|unless\\|isset\\)\\>"
    .. ",@foreach\\>:@endforeach\\>,@forelse\\>:@empty\\>:@endforelse\\>,@switch\\>:@case\\>:@endswitch\\>"
    .. ",@section\\>:@\\%(endsection\\|show\\|stop\\)\\>,@push\\>:@endpush\\>,@once\\>:@endonce\\>"
end
local ok, lsp = pcall(require, "grav.lsp")
if ok then
  pcall(lsp.start)
  vim.keymap.set("n", "gd", vim.lsp.buf.definition, { buffer = true, silent = true, desc = "Grav: go to the view" })
  vim.keymap.set("n", "gO", vim.lsp.buf.document_symbol, { buffer = true, silent = true, desc = "Grav: template outline" })
end
