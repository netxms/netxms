/*
 * Accessibility check for Browser widgets with inline document (RWT.INLINE).
 *
 * RAP client decides whether it can access document in browser widget (required for browser functions,
 * Browser.execute() and Browser.evaluate()) by looking for domain of the document in widget's source. For inline
 * document source is the document text, so result of that check depends on document content. Inline document
 * is loaded through srcdoc attribute of not sandboxed iframe and has same origin as the console page, so it is
 * accessible when loaded, unless user has navigated iframe to another site.
 */
(function()
{
   if ((typeof rwt === 'undefined') || (rwt.widgets == null) || (rwt.widgets.Browser == null))
      return;

   // RAP class system adds members to class prototype on first instantiation, which would replace
   // method installed here, so class is initialized before patching
   rwt.qx.Class.__initializeClass(rwt.widgets.Browser);

   var proto = rwt.widgets.Browser.prototype;
   var isContentAccessible = proto._isContentAccessible;
   proto._isContentAccessible = function()
   {
      if (!this.isInline())
         return isContentAccessible.call(this);
      if (!this._isLoaded)
         return false;
      try
      {
         var doc = this.getContentDocument();
         return (doc != null) && (doc.domain === document.domain);
      }
      catch(e)
      {
         return false;   // document from another origin
      }
   };
})();
