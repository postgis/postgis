<?xml version="1.0" encoding="UTF-8"?>
<xsl:stylesheet xmlns:xsl="http://www.w3.org/1999/XSL/Transform"
                xmlns:d="http://docbook.org/ns/docbook"
                xmlns:exsl="http://exslt.org/common"
                xmlns:h="http://www.w3.org/1999/xhtml"
                xmlns:mml="http://www.w3.org/1998/Math/MathML"
                xmlns="http://www.w3.org/1999/xhtml"
                exclude-result-prefixes="d exsl h mml"
                version="1.0">

<!--
  DocBook emits both programlisting and screen as bare <pre> elements.
  Keep the original <pre> output, but add real visible labels around the
  generated block so code/input and output remain distinguishable without
  relying on color or CSS-generated content.
-->
<xsl:include href="postgis-block-labels-common.xsl"/>
<xsl:param name="postgis.visual.manifest" select="''"/>
<xsl:param name="postgis.visual.version" select="''"/>

<!-- A chapter may have no language attribute of its own. Let browsers
     and screen readers use the language of the book on every page. -->
<xsl:template name="root.attributes">
  <xsl:call-template name="language.attribute">
    <xsl:with-param name="node" select="/*"/>
  </xsl:call-template>
  <xsl:call-template name="xml.language.attribute">
    <xsl:with-param name="node" select="/*"/>
  </xsl:call-template>
</xsl:template>

<!-- DocBook emits an empty <div class="titlepage"/> before each function.
     In text/html the slash does not close the div. The next function and
     its output controls then become descendants of the previous one. -->
<xsl:template name="refentry.titlepage"/>

<!-- HTML parsers only enter MathML integration for the unprefixed <math>
     element.  Emit MathML's default namespace so browsers typeset equations. -->
<xsl:template match="mml:*">
  <xsl:element name="{local-name()}" namespace="http://www.w3.org/1998/Math/MathML">
    <xsl:copy-of select="@*"/>
    <xsl:apply-templates/>
  </xsl:element>
</xsl:template>

<!-- Keep a semantic hook around literal syntax collections.  The upstream
     DocBook itemized-list template uses role internally and does not retain it
     in the generated HTML class list. -->
<xsl:template match="d:itemizedlist[@role = 'postgis-syntax-list'] | d:itemizedlist[@role = 'postgis-syntax-comparison']">
  <div>
    <xsl:attribute name="class">
      <xsl:text>postgis-syntax-list</xsl:text>
      <xsl:if test="@role = 'postgis-syntax-comparison'">
        <xsl:text> postgis-syntax-comparison</xsl:text>
      </xsl:if>
    </xsl:attribute>
    <xsl:apply-imports/>
  </div>
</xsl:template>

<xsl:template match="d:imagedata[@role = 'full-size-link']">
  <a class="postgis-full-size-figure" href="{$img.src.path}{@fileref}">
    <xsl:apply-imports/>
  </a>
</xsl:template>

<xsl:template match="@*|node()" mode="postgis-code-block-html">
  <xsl:param name="language"/>
  <xsl:copy>
    <xsl:apply-templates select="@*|node()" mode="postgis-code-block-html">
      <xsl:with-param name="language" select="$language"/>
    </xsl:apply-templates>
  </xsl:copy>
</xsl:template>


<xsl:template match="pre[contains(concat(' ', @class, ' '), ' programlisting ')] | h:pre[contains(concat(' ', @class, ' '), ' programlisting ')]" mode="postgis-code-block-html">
  <xsl:param name="language"/>
  <xsl:copy>
    <xsl:copy-of select="@*[name() != 'class' and name() != 'data-postgis-language']"/>
    <xsl:attribute name="class">
      <xsl:value-of select="normalize-space(@class)"/>
      <xsl:if test="$language != ''">
        <xsl:text> language-</xsl:text>
        <xsl:value-of select="$language"/>
      </xsl:if>
    </xsl:attribute>
    <xsl:if test="$language != ''">
      <xsl:attribute name="data-postgis-language">
        <xsl:value-of select="$language"/>
      </xsl:attribute>
    </xsl:if>
    <xsl:apply-templates select="node()" mode="postgis-code-block-html">
      <xsl:with-param name="language" select="$language"/>
    </xsl:apply-templates>
  </xsl:copy>
</xsl:template>

<!--
  DocBook XSL serializes external <script> links as self-closing XHTML.
  The published manual is commonly served as text/html, where a self-closing
  script tag swallows the body in browsers. Emit an explicit closing tag.
-->
<xsl:template name="make.script.link">
  <xsl:param name="script.filename" select="''"/>

  <xsl:variable name="src">
    <xsl:call-template name="relative.path.link">
      <xsl:with-param name="target.pathname" select="$script.filename"/>
    </xsl:call-template>
  </xsl:variable>

  <xsl:if test="string-length($script.filename) != 0">
    <script>
      <xsl:attribute name="src">
        <xsl:value-of select="$src"/>
      </xsl:attribute>
      <xsl:attribute name="type">
        <xsl:value-of select="$html.script.type"/>
      </xsl:attribute>
      <xsl:call-template name="other.script.attributes">
        <xsl:with-param name="script.filename" select="$script.filename"/>
      </xsl:call-template>
      <xsl:text> </xsl:text>
    </script>
  </xsl:if>
</xsl:template>

<xsl:template match="d:programlisting">
  <xsl:param name="suppress-numbers" select="'0'"/>
  <xsl:variable name="label.id" select="concat('postgis-block-label-', generate-id())"/>
  <xsl:variable name="copy.label">
    <xsl:call-template name="postgis-localized-block-label">
      <xsl:with-param name="kind" select="'copy'"/>
    </xsl:call-template>
  </xsl:variable>
  <xsl:variable name="copied.label">
    <xsl:call-template name="postgis-localized-block-label">
      <xsl:with-param name="kind" select="'copied'"/>
    </xsl:call-template>
  </xsl:variable>
  <xsl:variable name="copy.failed.label">
    <xsl:call-template name="postgis-localized-block-label">
      <xsl:with-param name="kind" select="'copy-failed'"/>
    </xsl:call-template>
  </xsl:variable>
  <xsl:variable name="code.text" select="normalize-space(.)"/>
  <xsl:variable name="code.text.upper"
                select="translate($code.text, 'abcdefghijklmnopqrstuvwxyz', 'ABCDEFGHIJKLMNOPQRSTUVWXYZ')"/>
  <xsl:variable name="looks.like.sql"
                select="starts-with($code.text.upper, 'SELECT ')
                        or starts-with($code.text.upper, 'WITH ')
                        or starts-with($code.text.upper, 'VALUES ')
                        or starts-with($code.text.upper, 'INSERT ')
                        or starts-with($code.text.upper, 'UPDATE ')
                        or starts-with($code.text.upper, 'DELETE ')
                        or starts-with($code.text.upper, 'SET ')
                        or starts-with($code.text.upper, 'CREATE ')
                        or starts-with($code.text.upper, 'ALTER ')
                        or starts-with($code.text.upper, 'DROP ')
                        or starts-with($code.text.upper, 'EXPLAIN ')
                        or starts-with($code.text.upper, 'ANALYZE ')
                        or starts-with($code.text.upper, 'VACUUM ')
                        or starts-with($code.text.upper, 'DO ')
                        or starts-with($code.text.upper, 'BEGIN;')
                        or starts-with($code.text.upper, 'COMMIT;')"/>
  <xsl:variable name="declared.language"
                select="translate(normalize-space(@language), 'ABCDEFGHIJKLMNOPQRSTUVWXYZ ', 'abcdefghijklmnopqrstuvwxyz-')"/>
  <xsl:variable name="effective.language">
    <xsl:choose>
      <xsl:when test="$declared.language != ''">
        <xsl:value-of select="$declared.language"/>
      </xsl:when>
      <xsl:when test="$looks.like.sql">sql</xsl:when>
    </xsl:choose>
  </xsl:variable>
  <xsl:variable name="next.screen" select="following-sibling::*[1][self::d:screen]"/>
  <xsl:variable name="next.screen.role.tokens"
                select="concat(' ', normalize-space($next.screen/@role), ' ')"/>
  <xsl:variable name="next.refentry.id" select="string(ancestor::d:refentry[1]/@xml:id)"/>
  <xsl:variable name="next.screen.ordinal">
    <xsl:choose>
      <xsl:when test="$next.refentry.id != ''">
        <xsl:value-of select="count($next.screen/preceding::d:screen[ancestor::d:refentry[1]/@xml:id = $next.refentry.id]) + 1"/>
      </xsl:when>
      <xsl:otherwise>
        <xsl:value-of select="count($next.screen/preceding::d:screen[not(ancestor::d:refentry)]) + 1"/>
      </xsl:otherwise>
    </xsl:choose>
  </xsl:variable>
  <xsl:variable name="next.manifest.visual"
                select="document($postgis.visual.manifest)/visual-examples/visual[@refentry = $next.refentry.id and @screen = string($next.screen.ordinal)]"/>
  <xsl:variable name="visual.id">
    <xsl:choose>
      <xsl:when test="$next.screen and $next.manifest.visual and contains($next.screen.role.tokens, ' visual-primary ') and $next.screen/@xml:id">
        <xsl:value-of select="$next.screen/@xml:id"/>
      </xsl:when>
      <xsl:when test="$next.screen"><xsl:value-of select="$next.manifest.visual/@id"/></xsl:when>
    </xsl:choose>
  </xsl:variable>
  <xsl:variable name="rendered.block">
    <xsl:apply-imports/>
  </xsl:variable>

  <div role="group" data-postgis-block="code">
    <xsl:if test="string($visual.id) != ''">
      <xsl:attribute name="data-postgis-visual-id"><xsl:value-of select="$visual.id"/></xsl:attribute>
    </xsl:if>
    <xsl:attribute name="class">
      <xsl:text>postgis-example-block postgis-example-code</xsl:text>
      <xsl:if test="$effective.language != ''">
        <xsl:text> postgis-example-language-</xsl:text>
        <xsl:value-of select="$effective.language"/>
      </xsl:if>
    </xsl:attribute>
    <xsl:if test="$effective.language != ''">
      <xsl:attribute name="data-postgis-language">
        <xsl:value-of select="$effective.language"/>
      </xsl:attribute>
    </xsl:if>
    <xsl:attribute name="aria-labelledby">
      <xsl:value-of select="$label.id"/>
    </xsl:attribute>
    <div class="postgis-example-header">
      <div class="postgis-example-label">
        <xsl:attribute name="id">
          <xsl:value-of select="$label.id"/>
        </xsl:attribute>
        <xsl:call-template name="postgis-localized-block-label">
          <xsl:with-param name="kind" select="'code'"/>
        </xsl:call-template>
      </div>
      <button class="postgis-copy-button" type="button" data-postgis-copy="code">
          <xsl:attribute name="aria-label">
            <xsl:value-of select="$copy.label"/>
          </xsl:attribute>
          <xsl:attribute name="title">
            <xsl:value-of select="$copy.label"/>
          </xsl:attribute>
          <xsl:attribute name="data-copy-label">
            <xsl:value-of select="$copy.label"/>
          </xsl:attribute>
          <xsl:attribute name="data-copied-label">
            <xsl:value-of select="$copied.label"/>
          </xsl:attribute>
          <xsl:attribute name="data-copy-failed-label">
            <xsl:value-of select="$copy.failed.label"/>
          </xsl:attribute>
          <xsl:value-of select="$copy.label"/>
      </button>
    </div>
    <xsl:apply-templates select="exsl:node-set($rendered.block)/node()" mode="postgis-code-block-html">
      <xsl:with-param name="language" select="$effective.language"/>
    </xsl:apply-templates>
  </div>
</xsl:template>

<xsl:template match="d:screen">
  <xsl:param name="suppress-numbers" select="'0'"/>
  <xsl:variable name="label.id" select="concat('postgis-block-label-', generate-id())"/>
  <xsl:variable name="role.tokens" select="concat(' ', normalize-space(@role), ' ')"/>
  <xsl:variable name="refentry.id" select="string(ancestor::d:refentry[1]/@xml:id)"/>
  <xsl:variable name="screen.ordinal">
    <xsl:choose>
      <xsl:when test="$refentry.id != ''">
        <xsl:value-of select="count(preceding::d:screen[ancestor::d:refentry[1]/@xml:id = $refentry.id]) + 1"/>
      </xsl:when>
      <xsl:otherwise>
        <xsl:value-of select="count(preceding::d:screen[not(ancestor::d:refentry)]) + 1"/>
      </xsl:otherwise>
    </xsl:choose>
  </xsl:variable>
  <xsl:variable name="manifest.visual"
                select="document($postgis.visual.manifest)/visual-examples/visual[@refentry = $refentry.id and @screen = string($screen.ordinal)]"/>
  <xsl:variable name="native.output"
                select="document($postgis.visual.manifest)/visual-examples/native-output[
                          @refentry = $refentry.id and
                          @screen = string($screen.ordinal) and
                          @format = 'hexewkb']"/>
  <xsl:variable name="show.text.label">
    <xsl:call-template name="postgis-localized-block-label">
      <xsl:with-param name="kind" select="'show-text'"/>
    </xsl:call-template>
  </xsl:variable>
  <xsl:variable name="hide.text.label">
    <xsl:call-template name="postgis-localized-block-label">
      <xsl:with-param name="kind" select="'hide-text'"/>
    </xsl:call-template>
  </xsl:variable>
  <xsl:variable name="show.output.text.label">
    <xsl:call-template name="postgis-localized-block-label">
      <xsl:with-param name="kind" select="'show-output-text'"/>
    </xsl:call-template>
  </xsl:variable>
  <xsl:variable name="hide.output.text.label">
    <xsl:call-template name="postgis-localized-block-label">
      <xsl:with-param name="kind" select="'hide-output-text'"/>
    </xsl:call-template>
  </xsl:variable>
  <!-- A figure is only emitted when the manifest actually holds an entry for
       this block.  Examples skipped at build time (unavailable backend, or the
       visual-skip role) never reach the manifest, and referencing their SVG
       would emit a broken image.  The same test guards visual.preferred so the
       text output is not hidden in favour of a figure that was never built. -->
  <xsl:variable name="visual.id">
    <xsl:choose>
      <xsl:when test="$manifest.visual and contains($role.tokens, ' visual-primary ') and @xml:id">
        <xsl:value-of select="@xml:id"/>
      </xsl:when>
      <xsl:otherwise><xsl:value-of select="$manifest.visual/@id"/></xsl:otherwise>
    </xsl:choose>
  </xsl:variable>
  <xsl:variable name="visual.preferred"
                select="string($visual.id) != ''
                        and not(contains($role.tokens, ' text-primary '))
                        and $manifest.visual/@preferred = 'true'"/>

  <div role="group" data-postgis-block="output">
    <xsl:attribute name="class">
      <xsl:text>postgis-example-block postgis-example-output</xsl:text>
      <xsl:if test="contains($role.tokens, ' psql-expanded ')">
        <xsl:text> postgis-example-output-expanded</xsl:text>
      </xsl:if>
    </xsl:attribute>
    <xsl:if test="contains($role.tokens, ' psql-expanded ')">
      <xsl:attribute name="data-postgis-output-layout">expanded</xsl:attribute>
    </xsl:if>
    <xsl:if test="string($visual.id) != ''">
      <xsl:attribute name="data-postgis-visual-id"><xsl:value-of select="$visual.id"/></xsl:attribute>
    </xsl:if>
    <xsl:if test="$visual.preferred">
      <xsl:attribute name="data-postgis-output-preference">visual</xsl:attribute>
    </xsl:if>
    <xsl:attribute name="data-postgis-show-text-label"><xsl:value-of select="$show.text.label"/></xsl:attribute>
    <xsl:attribute name="data-postgis-hide-text-label"><xsl:value-of select="$hide.text.label"/></xsl:attribute>
    <xsl:attribute name="data-postgis-show-output-text-label"><xsl:value-of select="$show.output.text.label"/></xsl:attribute>
    <xsl:attribute name="data-postgis-hide-output-text-label"><xsl:value-of select="$hide.output.text.label"/></xsl:attribute>
    <xsl:attribute name="aria-labelledby">
      <xsl:value-of select="$label.id"/>
    </xsl:attribute>
    <div class="postgis-example-header">
      <div class="postgis-output-heading">
        <span class="postgis-example-label" id="{$label.id}">
          <xsl:call-template name="postgis-localized-block-label">
            <xsl:with-param name="kind" select="'output'"/>
          </xsl:call-template>
        </span>
        <xsl:if test="$native.output or contains($role.tokens, ' geometry-as-text ')">
          <xsl:text> · </xsl:text>
          <a class="postgis-output-format-note">
            <xsl:attribute name="href">
              <xsl:call-template name="href.target">
                <xsl:with-param name="object" select="key('id', 'example-geometry-output')"/>
              </xsl:call-template>
            </xsl:attribute>
            <span class="postgis-output-format-text">
              <xsl:call-template name="postgis-localized-block-label">
                <xsl:with-param name="kind" select="'geometry-shown-as-text'"/>
              </xsl:call-template>
            </span>
            <xsl:if test="$native.output">
              <span class="postgis-output-format-hexewkb" hidden="hidden">
                <xsl:call-template name="postgis-localized-block-label">
                  <xsl:with-param name="kind" select="'geometry-shown-as-hexewkb'"/>
                </xsl:call-template>
              </span>
            </xsl:if>
          </a>
        </xsl:if>
      </div>
      <xsl:if test="$native.output">
        <select class="postgis-output-representation" hidden="hidden">
          <xsl:attribute name="aria-label">
            <xsl:call-template name="postgis-localized-block-label">
              <xsl:with-param name="kind" select="'geometry-representation'"/>
            </xsl:call-template>
          </xsl:attribute>
          <option value="text">
            <xsl:call-template name="postgis-localized-block-label">
              <xsl:with-param name="kind" select="'format-text'"/>
            </xsl:call-template>
          </option>
          <option value="hexewkb">
            <xsl:call-template name="postgis-localized-block-label">
              <xsl:with-param name="kind" select="'format-hexewkb'"/>
            </xsl:call-template>
          </option>
        </select>
      </xsl:if>
    </div>
    <xsl:apply-imports/>
    <xsl:if test="$native.output">
      <pre class="screen postgis-native-output" hidden="hidden"><xsl:value-of select="$native.output"/></pre>
    </xsl:if>
  </div>
  <xsl:if test="string($visual.id) != ''">
    <xsl:variable name="figure.label">
      <xsl:call-template name="postgis-localized-block-label">
        <xsl:with-param name="kind" select="'figure'"/>
      </xsl:call-template>
    </xsl:variable>
    <div class="postgis-geometry-figure" data-postgis-built-geometry="true">
      <xsl:attribute name="data-postgis-show-figure-label">
        <xsl:call-template name="postgis-localized-block-label">
          <xsl:with-param name="kind" select="'show-figure'"/>
        </xsl:call-template>
      </xsl:attribute>
      <xsl:attribute name="data-postgis-hide-figure-label">
        <xsl:call-template name="postgis-localized-block-label">
          <xsl:with-param name="kind" select="'hide-figure'"/>
        </xsl:call-template>
      </xsl:attribute>
      <xsl:attribute name="data-postgis-visual-id"><xsl:value-of select="$visual.id"/></xsl:attribute>
      <div class="postgis-example-header">
        <div class="postgis-example-label">
          <xsl:value-of select="$figure.label"/>
        </div>
      </div>
      <xsl:variable name="visual.src">
        <xsl:value-of select="concat($img.src.path, 'images/visual-examples/', $visual.id, '.svg')"/>
        <xsl:if test="$postgis.visual.version != ''">
          <xsl:value-of select="concat('?v=', $postgis.visual.version)"/>
        </xsl:if>
      </xsl:variable>
      <object type="image/svg+xml">
        <xsl:if test="$manifest.visual/@width">
          <xsl:attribute name="width"><xsl:value-of select="$manifest.visual/@width"/></xsl:attribute>
        </xsl:if>
        <xsl:if test="$manifest.visual/@height">
          <xsl:attribute name="height"><xsl:value-of select="$manifest.visual/@height"/></xsl:attribute>
        </xsl:if>
        <xsl:attribute name="class">
          <xsl:text>postgis-geometry-figure-body</xsl:text>
          <xsl:if test="$manifest.visual/@kind = 'image-output'">
            <xsl:text> postgis-image-output-figure-body</xsl:text>
          </xsl:if>
        </xsl:attribute>
        <xsl:attribute name="data">
          <xsl:value-of select="$visual.src"/>
        </xsl:attribute>
        <img class="postgis-geometry-figure-fallback">
          <xsl:attribute name="src"><xsl:value-of select="$visual.src"/></xsl:attribute>
          <xsl:attribute name="alt">
            <xsl:value-of select="$figure.label"/>
            <xsl:if test="$refentry.id != ''">
              <xsl:text> · </xsl:text><xsl:value-of select="$refentry.id"/>
            </xsl:if>
            <xsl:text> · </xsl:text><xsl:value-of select="$screen.ordinal"/>
          </xsl:attribute>
        </img>
      </object>
    </div>
  </xsl:if>
</xsl:template>

</xsl:stylesheet>
