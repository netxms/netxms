/**
 * Find support for web StyledText: search, mark and scroll to current match.
 * Inlined into the StyledText page; text offsets count each <br> as one character.
 */
window.nxFind = (function() {
   var useHighlight = !!(window.CSS && CSS.highlights && window.Highlight);
   var text = null;
   var nodes = null;
   var matchStart = -1;
   var matchEnd = -1;
   var markRange = null;

   function buildIndex() {
      var parts = [];
      var position = 0;
      nodes = [];
      var walker = document.createTreeWalker(document.getElementById('textArea'), NodeFilter.SHOW_TEXT | NodeFilter.SHOW_ELEMENT, null);
      var node;
      while((node = walker.nextNode()) !== null) {
         if (node.nodeType === Node.TEXT_NODE) {
            nodes.push({ node: node, start: position });
            parts.push(node.nodeValue);
            position += node.nodeValue.length;
         } else if (node.nodeName === 'BR') {
            nodes.push({ node: node, start: position });
            parts.push('\n');
            position++;
         }
      }
      text = parts.join('');
   }

   // Index of last node whose start is before (or at, when inclusive) given offset
   function findNode(offset, inclusive) {
      var low = 0, high = nodes.length - 1, result = 0;
      while(low <= high) {
         var mid = (low + high) >> 1;
         if (inclusive ? (nodes[mid].start <= offset) : (nodes[mid].start < offset)) {
            result = mid;
            low = mid + 1;
         } else {
            high = mid - 1;
         }
      }
      return nodes[result];
   }

   function sameRange(a, b) {
      return (a.compareBoundaryPoints(Range.START_TO_START, b) === 0) && (a.compareBoundaryPoints(Range.END_TO_END, b) === 0);
   }

   function clearMark() {
      if (useHighlight) {
         CSS.highlights.delete('nxmc-find');
      } else if (markRange !== null) {
         var selection = window.getSelection();
         if ((selection.rangeCount === 1) && sameRange(selection.getRangeAt(0), markRange))
            selection.removeAllRanges();
      }
      markRange = null;
   }

   function scrollIntoView(range) {
      var rect = range.getBoundingClientRect();
      var dx = 0, dy = 0;
      if ((rect.top < 0) || (rect.bottom > window.innerHeight))
         dy = rect.top - (window.innerHeight - rect.height) / 2;
      if ((rect.left < 0) || (rect.right > window.innerWidth))
         dx = rect.left - (window.innerWidth - rect.width) / 2;
      if ((dx !== 0) || (dy !== 0))
         window.scrollBy(dx, dy);
   }

   // Query never contains a line break, so both ends of a match are inside text nodes
   function mark(start, end) {
      var first = findNode(start, true);
      var last = findNode(end, false);
      var range = document.createRange();
      range.setStart(first.node, start - first.start);
      range.setEnd(last.node, end - last.start);

      clearMark();
      if (useHighlight) {
         CSS.highlights.set('nxmc-find', new Highlight(range));
      } else {
         var selection = window.getSelection();
         selection.removeAllRanges();
         selection.addRange(range);
      }
      markRange = range;
      matchStart = start;
      matchEnd = end;
      scrollIntoView(range);
   }

   function reset() {
      clearMark();
      matchStart = -1;
      matchEnd = -1;
      text = null;
      nodes = null;
   }

   function find(query, mode) {
      if (query.length === 0) {
         reset();
         return true;
      }

      if (text === null)
         buildIndex();

      var regexp = new RegExp(query.replace(/[.*+?^${}()|[\]\\]/g, '\\$&'), 'gi');
      var found = null, match;
      if (mode === 'previous') {
         // Scan windows ending at current match start, doubling them until a match starts inside
         var limit = (matchStart >= 0) ? matchStart : text.length;
         var head = text.slice(0, Math.min(text.length, limit + query.length - 1));
         var from = limit;
         for(var size = 4096; (found === null) && (from > 0); size *= 2) {
            from = Math.max(0, limit - size);
            regexp.lastIndex = from;
            while(((match = regexp.exec(head)) !== null) && (match.index < limit)) {
               found = match;
               regexp.lastIndex = match.index + 1;
            }
         }
      } else {
         regexp.lastIndex = (matchStart < 0) ? 0 : ((mode === 'next') ? matchEnd : matchStart);
         found = regexp.exec(text);
      }

      if (found === null)
         return false;
      mark(found.index, found.index + found[0].length);
      return true;
   }

   return {
      find: find,
      reset: reset,
      invalidate: function() {
         text = null;
         nodes = null;
      }
   };
})();
